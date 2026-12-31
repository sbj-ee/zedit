#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wcast-align"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#endif
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <signal.h>
#include <unistd.h>

#include <cstdio>
#include <exception>
#include <string>
#include <utility>
#include <vector>

#include "app.hpp"
#include "cli.hpp"
#include "font_manager.hpp"
#include "theme.hpp"
#include "update_ui.hpp"
#include "zedit/core/config.hpp"
#include "zedit/core/editor.hpp"
#include "zedit/core/file_io.hpp"
#include "zedit/core/update.hpp"
#include "zedit/core/update_service.hpp"
#include "zedit/core/version.hpp"
#include "zedit_icon.hpp"

namespace {

void glfw_error_callback(int error, const char* description) {
  std::fprintf(stderr, "GLFW error %d: %s\n", error, description);
}

// The window/taskbar icon, embedded at build time (see EmbedBinary.cmake)
// from assets/logo/zedit-128.png rather than loaded from a runtime path --
// there's no reliable "relative to the binary" asset directory once zedit
// is installed somewhere other than its build tree.
void set_window_icon(GLFWwindow* window) {
  int width = 0;
  int height = 0;
  int channels = 0;
  unsigned char* pixels = stbi_load_from_memory(kZeditIconPng, static_cast<int>(kZeditIconPng_len),
                                                 &width, &height, &channels, 4);
  if (pixels == nullptr) {
    return;  // Not fatal -- the OS just falls back to a generic window icon.
  }
  GLFWimage icon;
  icon.width = width;
  icon.height = height;
  icon.pixels = pixels;
  glfwSetWindowIcon(window, 1, &icon);
  stbi_image_free(pixels);
}

// Same embedded PNG, but as a GL texture for drawing inline in ImGui (the
// About popup) -- window-manager-level icon visibility (title bar/taskbar)
// varies a lot by desktop environment, so this is the one place the logo
// is guaranteed visible regardless of DE quirks. Returns 0 (ImTextureID's
// null value) on failure; callers just skip drawing it then.
ImTextureID load_icon_gl_texture() {
  int width = 0;
  int height = 0;
  int channels = 0;
  unsigned char* pixels = stbi_load_from_memory(kZeditIconPng, static_cast<int>(kZeditIconPng_len),
                                                 &width, &height, &channels, 4);
  if (pixels == nullptr) {
    return ImTextureID();
  }
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  stbi_image_free(pixels);
  return static_cast<ImTextureID>(texture);
}

bool make_editor(const zedit::frontend::CliArgs& cli, zedit::core::Editor& out) {
  if (!cli.error.empty()) {
    std::fprintf(stderr, "zedit: %s\n", cli.error.c_str());
    return false;
  }
  if (cli.diff_mode) {
    try {
      // Both files must exist and be readable for `ze -d a b` -- a missing
      // path is an error, not a blank window.
      std::string content_a = zedit::core::read_file(cli.file_a);
      std::string content_b = zedit::core::read_file(cli.file_b);
      if (zedit::core::is_binary_content(content_a)) {
        std::fprintf(stderr, "zedit: cannot compare binary file: %s\n", cli.file_a.c_str());
        return false;
      }
      if (zedit::core::is_binary_content(content_b)) {
        std::fprintf(stderr, "zedit: cannot compare binary file: %s\n", cli.file_b.c_str());
        return false;
      }
      out = zedit::core::Editor::open_file(cli.file_a);
      out.diff_with(cli.file_b);
      return true;
    } catch (const zedit::core::FileIoError& e) {
      std::fprintf(stderr, "zedit: %s\n", e.what());
      return false;
    }
  }
  if (cli.file_a.empty()) {
    out = zedit::core::Editor();
    return true;
  }
  try {
    out = zedit::core::Editor::open_file(cli.file_a);
    return true;
  } catch (const zedit::core::FileUnreadableError& e) {
    // Deliberately does NOT use the file's name here, unlike the new-file
    // case below -- attaching it to this empty buffer would let a later
    // save silently replace the file that couldn't be read.
    std::fprintf(stderr, "zedit: %s (starting with an empty, unnamed buffer)\n", e.what());
    out = zedit::core::Editor();
    out.report_error(e.what());  // stderr is invisible when launched from a desktop
    return true;
  } catch (const zedit::core::FileIoError& e) {
    std::fprintf(stderr, "zedit: %s (starting with an empty buffer)\n",
                 e.what());
    out = zedit::core::Editor::new_file(cli.file_a);
    return true;
  }
}

// Loaded once at startup, applied to the editor and the frontend theme.
// Lua errors are printed but never abort startup -- a broken config
// shouldn't leave the user unable to open the editor to go fix it.
void apply_config(zedit::core::Editor& editor) {
  zedit::core::ConfigResult config =
      zedit::core::load_config_file(zedit::core::default_config_path());
  if (config.options.tabstop.has_value()) {
    editor.set_tabstop(*config.options.tabstop);
  }
  editor.set_normal_remap(config.normal_remap);
  zedit::frontend::apply_color_overrides(config.colors);
  for (const std::string& err : config.errors) {
    std::fprintf(stderr, "zedit: config error: %s\n", err.c_str());
  }
}

}  // namespace

int main(int argc, char** argv) {
  // Writing to a language server that has exited must fail with EPIPE, not
  // kill the editor with SIGPIPE (exit 141) and lose unsaved buffers.
  ::signal(SIGPIPE, SIG_IGN);

  // Parse CLI and load initial buffer(s) before creating a window so an
  // invalid invocation (e.g. `ze -d` with missing/binary files) exits
  // cleanly with an error instead of flashing a blank window.
  zedit::frontend::CliArgs cli = zedit::frontend::parse_cli_args(argc, argv);
  // --version and --help print and exit before any editor, buffer, swap
  // file or window exists.
  if (cli.action == zedit::frontend::CliAction::ShowVersion) {
    std::printf("zedit %s\n", zedit::core::version_string());
    return 0;
  }
  if (cli.action == zedit::frontend::CliAction::ShowHelp) {
    std::fwrite(zedit::frontend::kCliUsage.data(), 1, zedit::frontend::kCliUsage.size(), stdout);
    return 0;
  }
  if (!cli.error.empty() && cli.error.rfind("unknown option:", 0) == 0) {
    std::fprintf(stderr, "zedit: %s\n%.*s", cli.error.c_str(),
                 static_cast<int>(zedit::frontend::kCliUsage.size()),
                 zedit::frontend::kCliUsage.data());
    return 2;
  }
  zedit::core::Editor editor;
  if (!make_editor(cli, editor)) {
    return 1;
  }

  glfwSetErrorCallback(glfw_error_callback);
  if (!glfwInit()) {
    return 1;
  }

  const char* glsl_version = "#version 150";
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
  glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif
#ifdef GLFW_X11_CLASS_NAME
  // Lets a desktop entry's StartupWMClass=zedit match this window, which is
  // how many taskbars/docks (esp. GNOME Shell) look up an app's icon rather
  // than reading it live off the window -- see assets/linux/zedit.desktop.
  glfwWindowHintString(GLFW_X11_CLASS_NAME, "zedit");
  glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "zedit");
#endif
#ifdef GLFW_WAYLAND_APP_ID
  // WM_CLASS doesn't exist under native Wayland -- GNOME Shell (and other
  // Wayland shells) match a running window to zedit.desktop via the
  // xdg-shell app_id instead. Without this, the shell can't identify the
  // window and falls back to a generic icon and "Unknown" name.
  glfwWindowHintString(GLFW_WAYLAND_APP_ID, "zedit");
#endif

  GLFWwindow* window = glfwCreateWindow(1280, 800, "zedit", nullptr, nullptr);
  if (window == nullptr) {
    glfwTerminate();
    return 1;
  }
  glfwMakeContextCurrent(window);
  glfwSwapInterval(1);
  set_window_icon(window);
  ImTextureID icon_texture = load_icon_gl_texture();

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  // This app has no dockable/movable panels (no ImGuiConfigFlags_
  // DockingEnable, just a fixed menu bar/text view/status bar layout), so
  // there's nothing worth persisting across launches -- left at its
  // default, ImGui writes an "imgui.ini" into whatever directory `ze`
  // happens to be started from.
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

  ImFont* font = zedit::frontend::load_monospace_font(io, 18.0f);

  ImGui::StyleColorsDark();
  ImGui_ImplGlfw_InitForOpenGL(window, true);
  ImGui_ImplOpenGL3_Init(glsl_version);

  apply_config(editor);
  zedit::frontend::apply_chrome_style(ImGui::GetStyle());
  zedit::frontend::App app(std::move(editor), font, icon_texture);

  // A plain main()-local, never moved -- see update_ui.hpp for why that
  // matters (a moved owner would dangle the background thread's captured
  // pointers). The startup check is quiet and at most once a day; Help >
  // Check for Updates is the manual one.
  zedit::core::UpdateConfig update_config;
  update_config.current_version = zedit::core::version_string();
  zedit::frontend::UpdateUi update_ui(update_config, zedit::core::UpdateState::default_path());
  update_ui.start_startup_check();

  std::string last_window_title = "zedit";
  while (!glfwWindowShouldClose(window)) {
    glfwPollEvents();
    // The close button and Cmd-Q (GLFW turns both into a close request) must
    // not just close the window: take the request back and let the app quit
    // now if every buffer is saved, or ask first if not.
    if (glfwWindowShouldClose(window)) {
      glfwSetWindowShouldClose(window, GLFW_FALSE);
      app.ask_quit();
    }

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    // Last line of defence: an exception escaping one frame is logged and
    // the editor keeps running (with the user's unsaved buffers) instead of
    // terminating. ImGui's error recovery closes any windows left open.
    try {
      app.render_frame(io, update_ui);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "zedit: error during frame: %s\n", e.what());
    }
    if (app.should_close()) {
      glfwSetWindowShouldClose(window, GLFW_TRUE);
    }

    // Keep the title bar in step with the current buffer, its unsaved
    // state and the app version; only call GLFW when it actually changed.
    {
      std::string title = app.window_title();
      if (title != last_window_title) {
        glfwSetWindowTitle(window, title.c_str());
        last_window_title = std::move(title);
      }
    }

    ImGui::Render();
    int display_w = 0;
    int display_h = 0;
    glfwGetFramebufferSize(window, &display_w, &display_h);
    glViewport(0, 0, display_w, display_h);
    glClearColor(0.08f, 0.08f, 0.1f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    glfwSwapBuffers(window);
  }

  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();

  // After an in-app update, "Restart Now" re-executes the installed binary
  // (reopening the current file) once the window is gone.
  const bool restart = update_ui.restart_requested();
  const std::string restart_binary = update_ui.restart_binary();
  const std::string restart_file = app.current_filename();

  glfwDestroyWindow(window);
  glfwTerminate();

  if (restart) {
    std::vector<char*> args;
    args.push_back(const_cast<char*>(restart_binary.c_str()));
    if (!restart_file.empty()) {
      args.push_back(const_cast<char*>(restart_file.c_str()));
    }
    args.push_back(nullptr);
    execv(restart_binary.c_str(), args.data());
    std::fprintf(stderr, "zedit: couldn't restart %s -- start zedit again to use the update\n",
                 restart_binary.c_str());
  }
  return 0;
}

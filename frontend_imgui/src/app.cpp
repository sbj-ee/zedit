#include "app.hpp"

#include "window_title.hpp"
#include "zedit/core/version.hpp"

#include <imgui.h>

#include <optional>
#include <algorithm>
#include <string>
#include <utility>

#include "zedit/core/clipboard_text.hpp"
#include "zedit/core/file_io.hpp"

#include "input_map.hpp"
#ifdef __APPLE__
#include "macos_pasteboard.hpp"
#elif defined(__linux__)
#include "linux_clipboard.hpp"
#endif
#include "menu_bar.hpp"
#include "recent_files.hpp"
#include "dialog.hpp"
#include "status_line.hpp"
#include "theme.hpp"
#include "update_ui.hpp"

namespace zedit::frontend {

App::App(zedit::core::Editor editor, ImFont* font, ImTextureID icon_texture)
    : editor_(std::move(editor)), font_(font), icon_texture_(icon_texture) {
  // Writes go through ImGui's GLFW backend (glfwSetClipboardString:
  // Wayland data-device, X11 CLIPBOARD, or NSPasteboard plain text).
  //
  // Reads always produce plain text. glfwGetClipboardString() only ever
  // asks for plain text, so a copy offering just HTML (some
  // Electron/Chromium paths) or just RTF (some Mac apps) made paste
  // silently do nothing. Instead, on macOS reads go straight to
  // NSPasteboard (read_macos_clipboard_text()); on Linux they go through
  // read_linux_clipboard_text() -- zedit's own X11 CLIPBOARD reader, or
  // wl-paste on Wayland -- which converts those flavors to plain text by
  // the same rule. Elsewhere GLFW's plain-text read goes through the same
  // normalization.
#if defined(__linux__) && !defined(__APPLE__)
  // Every clipboard write zedit makes -- the editor's yanks through the
  // bridge below and Ctrl-C in ImGui text fields alike -- goes through
  // ImGui's GLFW setter. Wrapped (not replaced) so the X11 reader can tell
  // when zedit itself owns the clipboard; see note_linux_clipboard_write().
  static void (*glfw_set_clipboard)(ImGuiContext*, const char*) = nullptr;
  ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();
  if (platform_io.Platform_SetClipboardTextFn != nullptr && glfw_set_clipboard == nullptr) {
    glfw_set_clipboard = platform_io.Platform_SetClipboardTextFn;
    platform_io.Platform_SetClipboardTextFn = [](ImGuiContext* ctx, const char* text) {
      glfw_set_clipboard(ctx, text);
      note_linux_clipboard_write();
    };
  }
#endif
  editor_.set_clipboard_bridge(zedit::core::Editor::ClipboardBridge{
      []() -> std::optional<std::string> {
#ifdef __APPLE__
        return read_macos_clipboard_text();
#elif defined(__linux__)
        return read_linux_clipboard_text();
#else
        const char* text = ImGui::GetClipboardText();
        if (text == nullptr) return std::nullopt;
        zedit::core::ClipboardFlavors flavors;
        flavors.plain_text = std::string(text);
        return zedit::core::clipboard_plain_text(flavors);
#endif
      },
      [](const std::string& text) { ImGui::SetClipboardText(text.c_str()); },
  });
}

void App::render_frame(ImGuiIO& io, UpdateUi& update_ui) {
  editor_.poll_lsp();
  editor_.poll_recovery();

  update_ui.poll();

  // Recorded here rather than at each individual "a file got opened" call
  // site (:e, the Open dialog, Save As, the initial CLI arg) -- catching
  // every filename change in one place, regardless of how it happened.
  if (!editor_.filename().empty() && editor_.filename() != last_recorded_filename_) {
    add_recent_file(editor_.filename());
    last_recorded_filename_ = editor_.filename();
  }

  // While any modal popup is open, no keystroke should also reach the
  // editor underneath -- otherwise typing into a popup's field (or even
  // just pressing keys over a popup with no text field at all, like
  // About) simultaneously fires vim keybindings against the document.
  // Gated on "any popup open" rather than io.WantTextInput specifically:
  // the latter is only true while some *text widget* has focus, which
  // depends on every popup remembering to call SetKeyboardFocusHere on
  // one (missed twice already -- see file_dialog.cpp and
  // find_replace_dialog.cpp's history) and is simply false for a
  // text-free popup like About, where input would otherwise leak through
  // for as long as it's open.
  bool any_popup_open =
      ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
  if (!any_popup_open) {
    for (const zedit::core::KeyEvent& ev : collect_key_events(io)) {
      // Any keypress dismisses a currently-shown hover popup (it still
      // goes on to perform its normal action -- this isn't a modal "eat
      // the key that closes me" popup, just a tooltip that clears on the
      // next input).
      if (editor_.hover_text().has_value()) {
        editor_.dismiss_hover();
      }
      editor_.handle_key(ev);
    }
  }

  render_menu_bar(editor_, icon_texture_, word_wrap_, show_whitespace_, update_ui);
  update_ui.render_modals(editor_);
  if (update_ui.restart_requested()) {
    editor_.request_quit();  // main() re-executes the new binary after the window closes
  }

  render_quit_prompt();
  render_save_conflict_prompt();

  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->WorkPos);
  ImGui::SetNextWindowSize(viewport->WorkSize);

  ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
                            ImGuiWindowFlags_NoResize |
                            ImGuiWindowFlags_NoMove |
                            ImGuiWindowFlags_NoCollapse |
                            ImGuiWindowFlags_NoBringToFrontOnFocus;
  ImGui::Begin("zedit_main", nullptr, flags);

  float status_line_height = ImGui::GetTextLineHeightWithSpacing() + 6.0f;
  float content_height = ImGui::GetContentRegionAvail().y - status_line_height;
  float content_width = ImGui::GetContentRegionAvail().x;

  size_t window_count = editor_.window_count();
  if (text_views_.size() != window_count) {
    text_views_.resize(window_count);
  }

  size_t real_current = editor_.current_window_index();
  size_t focus_after_click = real_current;
  bool side_by_side = editor_.split_layout() == zedit::core::SplitLayout::SideBySide;

  float pane_height =
      side_by_side ? content_height : content_height / static_cast<float>(window_count);
  float pane_width = side_by_side ? content_width / static_cast<float>(window_count) : 0.0f;

  for (size_t i = 0; i < window_count; ++i) {
    editor_.set_current_window(i);
    bool focused = (i == real_current);

    ImGui::PushID(static_cast<int>(i));
    // Split window: the focused pane gets focus_border and the others the dim
    // inactive_border, so focus is obvious. A single pane keeps the style's
    // own border color (the theme's "border").
    const bool split = window_count > 1;
    if (split) {
      ImGui::PushStyleColor(ImGuiCol_Border,
                            focused ? focus_border_color() : inactive_border_color());
    }
    bool clicked = text_views_[i].render(editor_, font_, pane_height, pane_width, word_wrap_,
                                          show_whitespace_);
    if (split) {
      ImGui::PopStyleColor();
    }
    ImGui::PopID();

    if (clicked) {
      focus_after_click = i;
    }
    if (side_by_side && i + 1 < window_count) {
      ImGui::SameLine();
    }
  }
  editor_.set_current_window(focus_after_click);

  render_status_line(editor_);

  ImGui::End();

  const std::optional<std::string>& hover = editor_.hover_text();
  if (hover.has_value() && real_current < text_views_.size()) {
    ImVec2 anchor = text_views_[real_current].cursor_screen_pos();
    ImGui::SetNextWindowPos(ImVec2(anchor.x, anchor.y + ImGui::GetTextLineHeightWithSpacing()));
    ImGui::SetNextWindowBgAlpha(0.96f);
    ImGuiWindowFlags hover_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                    ImGuiWindowFlags_NoMove |
                                    ImGuiWindowFlags_NoFocusOnAppearing |
                                    ImGuiWindowFlags_AlwaysAutoResize;
    ImGui::Begin("zedit_hover_popup", nullptr, hover_flags);
    ImGui::PushFont(font_);
    ImGui::TextUnformatted(hover->c_str());
    ImGui::PopFont();
    ImGui::End();
  }

  // Crash-recovery offer: deferred to the first frame after open so ImGui is
  // up (CLI initial path included). OpenPopup once when the offer appears.
  if (editor_.pending_recovery().has_value()) {
    if (!recovery_popup_opened_) {
      ImGui::OpenPopup("Recover unsaved changes");
      recovery_popup_opened_ = true;
    }
  } else {
    recovery_popup_opened_ = false;
  }
  if (ImGui::BeginPopupModal("Recover unsaved changes", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    const auto& offer = editor_.pending_recovery();
    std::string label = offer ? offer->path : std::string{};
    // Show basename when possible.
    auto slash = label.find_last_of("/\\");
    if (slash != std::string::npos) {
      label = label.substr(slash + 1);
    }
    const std::string recover_msg = "Recover unsaved changes to \"" + label + "\"?";
    ImGui::Text("%s", recover_msg.c_str());
    ImGui::Spacing();
    const float recover_bw = dialog_button_shared_width({"Recover", "Discard"});
    ensure_dialog_min_width(std::max(ImGui::CalcTextSize(recover_msg.c_str()).x,
                                     dialog_button_row_width(2, recover_bw)));
    if (dialog_button("Recover", recover_bw)) {
      editor_.accept_recovery();
      ImGui::CloseCurrentPopup();
      recovery_popup_opened_ = false;
    }
    ImGui::SameLine();
    if (dialog_button("Discard", recover_bw)) {
      editor_.discard_recovery();
      ImGui::CloseCurrentPopup();
      recovery_popup_opened_ = false;
    }
    ImGui::EndPopup();
  }


}

// Quit with unsaved changes (File > Quit, Cmd-Q, the window close button):
// asks about each buffer with unsaved changes in turn -- showing it first --
// Save (Save As... for an unnamed one) / Don't Save / Cancel, plus a
// "Discard All & Quit" shortcut. Quits once nothing is left dirty.
void App::render_quit_prompt() {
  static constexpr const char* kTitle = "Unsaved changes";
  static std::string save_error;

  if (quit_save_as_requested_) {
    quit_save_as_requested_ = false;
    ImGui::OpenPopup("Save As");  // top level, rendered by render_menu_bar()
  } else if (editor_.quit_prompt_pending() &&
             !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
    save_error.clear();
    ImGui::OpenPopup(kTitle);
  }

  // Button labels (and therefore the min dialog width) depend on whether
  // this buffer already has a name. Compute them before Begin so the
  // size constraint is in place on the first frame.
  std::optional<size_t> idx_for_width = editor_.first_dirty_buffer();
  const char* save_label = "Save";
  std::string quit_msg;
  std::string others_msg;
  int quit_button_count = 4;
  if (idx_for_width) {
    std::string name = editor_.buffer_filename(*idx_for_width);
    const bool named = !name.empty();
    save_label = named ? "Save" : "Save As...";
    if (!named) {
      name = "[No Name]";
    } else if (auto slash = name.find_last_of("/\\"); slash != std::string::npos) {
      name = name.substr(slash + 1);
    }
    quit_msg = "Save changes to \"" + name + "\" before quitting?";
    size_t others = 0;
    for (size_t i = *idx_for_width + 1; i < editor_.buffer_count(); ++i) {
      if (editor_.buffer_dirty(i)) ++others;
    }
    if (others > 0) {
      others_msg = std::to_string(others) + " other buffer" + (others == 1 ? "" : "s") +
                   " also unsaved.";
    }
  }
  const float quit_bw =
      dialog_button_shared_width({save_label, "Don't Save", "Discard All & Quit", "Cancel"});
  const float quit_row = dialog_button_row_width(quit_button_count, quit_bw);
  const float quit_text = std::max(ImGui::CalcTextSize(quit_msg.c_str()).x,
                                   ImGui::CalcTextSize(others_msg.c_str()).x);
  prepare_dialog_min_width(kTitle, std::max(quit_row, quit_text));

  if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }

  std::optional<size_t> idx = editor_.first_dirty_buffer();
  if (!idx) {
    // Everything was saved or discarded: finish the quit.
    editor_.request_quit();
    editor_.cancel_quit_prompt();
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  if (editor_.current_buffer_index() != *idx) {
    editor_.switch_to_buffer(*idx);  // so Save As and the user see this buffer
  }

  const bool named = !editor_.buffer_filename(*idx).empty();

  ImGui::Text("%s", quit_msg.c_str());
  if (!others_msg.empty()) {
    ImGui::TextDisabled("%s", others_msg.c_str());
  }
  if (!save_error.empty()) {
    ImGui::TextColored(ImVec4(0.9f, 0.35f, 0.35f, 1.0f), "%s", save_error.c_str());
  }
  ImGui::Spacing();
  ensure_dialog_min_width(std::max(quit_row, quit_text));

  if (dialog_button(save_label, quit_bw)) {
    if (named) {
      try {
        editor_.save();
        save_error.clear();
      } catch (const zedit::core::FileChangedOnDiskError&) {
        // Hand over to the save-conflict prompt; the user can quit again
        // once that's settled.
        editor_.cancel_quit_prompt();
        ImGui::CloseCurrentPopup();
      } catch (const zedit::core::FileIoError& e) {
        save_error = e.what();
      }
    } else {
      quit_save_as_requested_ = true;
      ImGui::CloseCurrentPopup();  // reopens by itself if Save As is cancelled
    }
  }
  ImGui::SameLine();
  if (dialog_button("Don't Save", quit_bw)) {
    editor_.discard_buffer();
    save_error.clear();
  }
  ImGui::SameLine();
  if (dialog_button("Discard All & Quit", quit_bw)) {
    editor_.discard_all_and_quit();
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (dialog_button("Cancel", quit_bw) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    editor_.cancel_quit_prompt();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

// Ctrl-S, :w or File > Save on a file something else changed after it was
// opened: nothing has been written yet, so ask which version to keep.
void App::render_save_conflict_prompt() {
  static constexpr const char* kTitle = "File changed on disk";
  static std::string error;

  if (editor_.save_conflict_pending() &&
      !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
    error.clear();
    ImGui::OpenPopup(kTitle);
  }

  std::string name = editor_.filename();
  if (auto slash = name.find_last_of("/\\"); slash != std::string::npos) {
    name = name.substr(slash + 1);
  }
  const std::string message = "\"" + name + "\" was changed by another program.";
  const char* hint = "Overwrite keeps your version; Reload keeps the one on disk (undo brings yours back).";
  const float bw = dialog_button_shared_width({"Overwrite", "Reload", "Cancel"});
  const float width = std::max({dialog_button_row_width(3, bw),
                                ImGui::CalcTextSize(message.c_str()).x,
                                ImGui::CalcTextSize(hint).x});
  prepare_dialog_min_width(kTitle, width);
  if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  ImGui::TextUnformatted(message.c_str());
  ImGui::TextDisabled("%s", hint);
  if (!error.empty()) {
    ImGui::TextColored(ImVec4(0.9f, 0.35f, 0.35f, 1.0f), "%s", error.c_str());
  }
  ImGui::Spacing();
  ensure_dialog_min_width(width);

  const bool overwrite = dialog_button("Overwrite", bw);
  ImGui::SameLine();
  const bool reload = dialog_button("Reload", bw);
  ImGui::SameLine();
  const bool cancel = dialog_button("Cancel", bw) || ImGui::IsKeyPressed(ImGuiKey_Escape);
  if (overwrite || reload) {
    try {
      if (overwrite) {
        editor_.save(/*force=*/true);
      } else {
        editor_.reload_from_disk();
      }
      editor_.report_error("");  // the "changed on disk" message is settled
      ImGui::CloseCurrentPopup();
    } catch (const zedit::core::FileIoError& e) {
      error = e.what();  // stays open
    }
  } else if (cancel) {
    editor_.cancel_save_conflict();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

std::string App::window_title() const {
  return format_window_title(zedit::core::version_string(), editor_.filename(), editor_.dirty());
}

}  // namespace zedit::frontend

#include "file_dialog.hpp"
#include "dialog.hpp"
#include "dialog_directory.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "zedit/core/file_io.hpp"

namespace zedit::frontend {

namespace fs = std::filesystem;
using zedit::core::Editor;

namespace {

// Matches the directory browser child width so path labels and the Path
// InputText stay aligned and never force the AlwaysAutoResize modal wider
// than the list (long paths used to shove the field off-screen).
constexpr float kBrowserWidth = 480.0f;

struct DirEntry {
  std::string name;
  bool is_dir;
};

// Unreadable directories (permissions, races with the real filesystem)
// just show up empty rather than crashing the popup.
std::vector<DirEntry> list_directory(const fs::path& dir) {
  std::vector<DirEntry> entries;
  std::error_code ec;
  auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
  if (ec) {
    return entries;
  }
  for (const auto& e : it) {
    entries.push_back(DirEntry{e.path().filename().string(), e.is_directory(ec)});
  }
  std::sort(entries.begin(), entries.end(), [](const DirEntry& a, const DirEntry& b) {
    if (a.is_dir != b.is_dir) {
      return a.is_dir > b.is_dir;  // directories first
    }
    return a.name < b.name;
  });
  return entries;
}

// Shared tree-browser widget used by both Open and Save As: ".." goes up
// a level, clicking a directory navigates into it (mutating current_dir
// in place), clicking a file reports its bare name. `double_clicked` is
// set when the reported file came from the second click of a
// double-click, so each popup can decide for itself what a double-click
// means (Open: load it now; Save As: use this filename now) without
// this shared widget needing to know either popup's semantics.
std::optional<std::string> render_directory_browser(fs::path& current_dir, bool& double_clicked) {
  std::optional<std::string> picked;
  double_clicked = false;
  ImGui::BeginChild("dir_browser_list", ImVec2(kBrowserWidth, 320.0f), true);
  if (current_dir != current_dir.root_path()) {
    if (ImGui::Selectable("..")) {
      current_dir = current_dir.parent_path();
    }
  }
  for (const DirEntry& entry : list_directory(current_dir)) {
    std::string label = entry.is_dir ? entry.name + "/" : entry.name;
    if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick)) {
      if (entry.is_dir) {
        current_dir /= entry.name;
      } else {
        picked = entry.name;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          double_clicked = true;
        }
      }
    }
  }
  ImGui::EndChild();
  return picked;
}

// Fits `path` into max_width pixels (current ImGui font). Prefers keeping
// the basename visible; inserts a Unicode ellipsis in the middle of the
// directory prefix when the full string is too wide. If even the basename
// overflows, end-ellipsizes it.
std::string fit_path_display(const std::string& path, float max_width) {
  if (path.empty() || ImGui::CalcTextSize(path.c_str()).x <= max_width) {
    return path;
  }

  constexpr std::string_view kEllipsis = "…";
  const float ellipsis_w = ImGui::CalcTextSize(kEllipsis.data(), kEllipsis.data() + kEllipsis.size()).x;

  const auto slash = path.find_last_of('/');
  const std::string basename = (slash == std::string::npos) ? path : path.substr(slash);
  const std::string prefix = (slash == std::string::npos) ? std::string() : path.substr(0, slash);

  const float base_w = ImGui::CalcTextSize(basename.c_str()).x;
  if (base_w + ellipsis_w >= max_width) {
    // Basename alone doesn't fit — keep a trailing fragment with leading ….
    std::string out = std::string(kEllipsis);
    for (size_t i = 0; i < basename.size(); ++i) {
      std::string candidate = std::string(kEllipsis) + basename.substr(basename.size() - 1 - i);
      if (ImGui::CalcTextSize(candidate.c_str()).x > max_width) {
        break;
      }
      out = std::move(candidate);
    }
    return out;
  }

  const float avail = max_width - base_w - ellipsis_w;
  if (prefix.empty() || avail <= 0.0f) {
    return std::string(kEllipsis) + basename;
  }

  // Grow a leading prefix until one more character would overflow `avail`.
  std::string head;
  head.reserve(prefix.size());
  for (char c : prefix) {
    std::string next = head + c;
    if (ImGui::CalcTextSize(next.c_str()).x > avail) {
      break;
    }
    head = std::move(next);
  }
  if (head.empty()) {
    return std::string(kEllipsis) + basename;
  }
  return head + std::string(kEllipsis) + basename;
}

// Current-directory label: truncated to the browser width, full path on
// hover. Keeps AlwaysAutoResize modals from growing wider than the list.
void render_current_dir_label(const fs::path& current_dir) {
  const std::string full = current_dir.string();
  const std::string shown = fit_path_display(full, kBrowserWidth);
  ImGui::TextUnformatted(shown.c_str());
  if (shown != full && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", full.c_str());
  }
}

// The process cwd is meaningless for a GUI app launched from Finder or
// `open` (it's typically the app bundle's own directory, not anywhere the
// user would recognize), so $HOME is the sane fallback when there's no
// open file to anchor on. Falls back further to cwd only if $HOME isn't
// set either.
fs::path home_directory() {
  if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
    return fs::path(home);
  }
  return fs::current_path();
}

// Resolves the directory a popup should start browsing from. Records any
// newly opened buffer first, then applies choose_dialog_directory(): the
// current buffer's directory if it has a path whose directory still
// exists, else the directory of the last file opened this session, else
// $HOME. Before 1.13.2 an unnamed buffer (for example after closing the
// file that was opened) always went back to $HOME.
fs::path starting_directory(Editor& ed) {
  DialogDirectoryMemory& memory = dialog_directory_memory();
  memory.observe(ed);
  return fs::path(choose_dialog_directory(ed.filename(), memory.last_opened_dir(),
                                         home_directory().string()));
}

}  // namespace

void render_open_file_popup(Editor& ed) {
  // Keep the session's last-opened directory current even while
  // this popup is closed.
  dialog_directory_memory().observe(ed);
  static fs::path current_dir;
  static std::array<char, 1024> path_buf{};
  static bool initialized = false;
  static std::string error_message;

  const float open_file_bw = dialog_button_shared_width({"Open", "Cancel"});
  prepare_dialog_min_width("Open File", std::max(kBrowserWidth, dialog_button_row_width(2, open_file_bw)));
  if (!ImGui::BeginPopupModal("Open File", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    // Not open (or just closed) this frame -- reset so the next time it
    // opens, it re-seeds from the editor's current file instead of
    // resuming wherever the last browse session left off.
    initialized = false;
    return;
  }

  bool just_opened = !initialized;
  if (!initialized) {
    current_dir = starting_directory(ed);
    path_buf[0] = '\0';
    error_message.clear();
    initialized = true;
  }

  render_current_dir_label(current_dir);
  ImGui::Separator();

  bool double_clicked = false;
  if (std::optional<std::string> picked = render_directory_browser(current_dir, double_clicked)) {
    std::string full = (current_dir / *picked).string();
    std::snprintf(path_buf.data(), path_buf.size(), "%s", full.c_str());
  }
  bool confirmed_by_doubleclick = double_clicked;

  if (just_opened) {
    // Without this, no widget has keyboard focus the first frame the
    // popup is open, so io.WantTextInput stays false and any keys typed
    // right away fall through to the editor underneath instead of this
    // field -- confirmed live: typed text landed in the buffer as vim
    // keystrokes rather than in the Path box. Must be called right
    // before the target widget, not earlier in the frame -- the tree
    // browser's child window has its own separate focus-counter scope,
    // so a call made before it wouldn't reliably reach this InputText.
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::TextUnformatted("Path");
  ImGui::SameLine();
  ImGui::PushItemWidth(kBrowserWidth - ImGui::CalcTextSize("Path ").x);
  bool confirmed = ImGui::InputText("##Path", path_buf.data(), path_buf.size(),
                                     ImGuiInputTextFlags_EnterReturnsTrue);
  if (path_buf[0] != '\0' && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", path_buf.data());
  }
  ImGui::PopItemWidth();
  ensure_dialog_min_width(std::max(kBrowserWidth, dialog_button_row_width(2, open_file_bw)));
  confirmed = dialog_button("Open", open_file_bw) || confirmed || confirmed_by_doubleclick;
  ImGui::SameLine();
  bool cancelled = dialog_button("Cancel", open_file_bw) || ImGui::IsKeyPressed(ImGuiKey_Escape);

  if (confirmed && path_buf[0] != '\0') {
    try {
      ed.open_buffer(path_buf.data());
      error_message.clear();
    } catch (const zedit::core::FileIoError& e) {
      // Keep the popup open so the message is actually visible instead
      // of vanishing the instant it appears.
      error_message = e.what();
      confirmed = false;
    }
  }
  if (!error_message.empty()) {
    ImGui::TextColored(ImVec4(0.9f, 0.35f, 0.35f, 1.0f), "%s", error_message.c_str());
  }
  if (confirmed || cancelled) {
    path_buf[0] = '\0';
    initialized = false;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void render_save_as_popup(Editor& ed) {
  // Keep the session's last-opened directory current even while
  // this popup is closed.
  dialog_directory_memory().observe(ed);
  static fs::path current_dir;
  static std::array<char, 512> filename_buf{};
  static bool initialized = false;
  static std::string error_message;

  const float save_as_bw = dialog_button_shared_width({"Save", "Cancel"});
  prepare_dialog_min_width("Save As", std::max(kBrowserWidth, dialog_button_row_width(2, save_as_bw)));
  if (!ImGui::BeginPopupModal("Save As", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    initialized = false;
    return;
  }

  bool just_opened = !initialized;
  if (!initialized) {
    current_dir = starting_directory(ed);
    std::string base =
        ed.filename().empty() ? std::string() : fs::path(ed.filename()).filename().string();
    std::snprintf(filename_buf.data(), filename_buf.size(), "%s", base.c_str());
    error_message.clear();
    initialized = true;
  }

  render_current_dir_label(current_dir);
  ImGui::Separator();

  bool double_clicked = false;
  if (std::optional<std::string> picked = render_directory_browser(current_dir, double_clicked)) {
    std::snprintf(filename_buf.data(), filename_buf.size(), "%s", picked->c_str());
  }
  bool confirmed_by_doubleclick = double_clicked;

  if (just_opened) {
    // See the identical comment in render_open_file_popup -- same bug,
    // same fix: focus the field the popup actually opened for, called
    // right before that widget rather than earlier in the frame.
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::TextUnformatted("Filename");
  ImGui::SameLine();
  ImGui::PushItemWidth(kBrowserWidth - ImGui::CalcTextSize("Filename ").x);
  bool confirmed = ImGui::InputText("##Filename", filename_buf.data(), filename_buf.size(),
                                     ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::PopItemWidth();
  ensure_dialog_min_width(std::max(kBrowserWidth, dialog_button_row_width(2, save_as_bw)));
  confirmed = dialog_button("Save", save_as_bw) || confirmed || confirmed_by_doubleclick;
  ImGui::SameLine();
  bool cancelled = dialog_button("Cancel", save_as_bw) || ImGui::IsKeyPressed(ImGuiKey_Escape);

  if (confirmed && filename_buf[0] != '\0') {
    std::string full = (current_dir / filename_buf.data()).string();
    try {
      ed.save_as(full);
      error_message.clear();
    } catch (const zedit::core::FileIoError& e) {
      // Keep the popup open so the message is actually visible instead
      // of vanishing the instant it appears.
      error_message = e.what();
      confirmed = false;
    }
  }
  if (!error_message.empty()) {
    ImGui::TextColored(ImVec4(0.9f, 0.35f, 0.35f, 1.0f), "%s", error_message.c_str());
  }
  if (confirmed || cancelled) {
    filename_buf[0] = '\0';
    initialized = false;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void render_compare_with_popup(Editor& ed) {
  // Keep the session's last-opened directory current even while
  // this popup is closed.
  dialog_directory_memory().observe(ed);
  static fs::path current_dir;
  static std::array<char, 1024> path_buf{};
  static bool initialized = false;
  static std::string error_message;

  const float compare_with_bw = dialog_button_shared_width({"Compare", "Cancel"});
  prepare_dialog_min_width("Compare With", std::max(kBrowserWidth, dialog_button_row_width(2, compare_with_bw)));
  if (!ImGui::BeginPopupModal("Compare With", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    initialized = false;
    return;
  }

  bool just_opened = !initialized;
  if (!initialized) {
    current_dir = starting_directory(ed);
    path_buf[0] = '\0';
    error_message.clear();
    initialized = true;
  }

  render_current_dir_label(current_dir);
  ImGui::Separator();

  bool double_clicked = false;
  if (std::optional<std::string> picked = render_directory_browser(current_dir, double_clicked)) {
    std::string full = (current_dir / *picked).string();
    std::snprintf(path_buf.data(), path_buf.size(), "%s", full.c_str());
  }
  bool confirmed_by_doubleclick = double_clicked;

  if (just_opened) {
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::TextUnformatted("Path");
  ImGui::SameLine();
  ImGui::PushItemWidth(kBrowserWidth - ImGui::CalcTextSize("Path ").x);
  bool confirmed = ImGui::InputText("##Path", path_buf.data(), path_buf.size(),
                                     ImGuiInputTextFlags_EnterReturnsTrue);
  if (path_buf[0] != '\0' && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", path_buf.data());
  }
  ImGui::PopItemWidth();
  ensure_dialog_min_width(std::max(kBrowserWidth, dialog_button_row_width(2, compare_with_bw)));
  confirmed = dialog_button("Compare", compare_with_bw) || confirmed || confirmed_by_doubleclick;
  ImGui::SameLine();
  bool cancelled = dialog_button("Cancel", compare_with_bw) || ImGui::IsKeyPressed(ImGuiKey_Escape);

  if (confirmed && path_buf[0] != '\0') {
    try {
      ed.diff_with(path_buf.data());
      error_message.clear();
    } catch (const zedit::core::FileIoError& e) {
      // Keep the popup open so the message is actually visible instead
      // of vanishing the instant it appears.
      error_message = e.what();
      confirmed = false;
    }
  }
  if (!error_message.empty()) {
    ImGui::TextColored(ImVec4(0.9f, 0.35f, 0.35f, 1.0f), "%s", error_message.c_str());
  }
  if (confirmed || cancelled) {
    path_buf[0] = '\0';
    initialized = false;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

}  // namespace zedit::frontend

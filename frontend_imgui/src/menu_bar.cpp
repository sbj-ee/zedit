#include "menu_bar.hpp"

#include <imgui.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "command_palette.hpp"
#include "dialog.hpp"
#include "file_dialog.hpp"
#include "file_finder.hpp"
#include "find_replace_dialog.hpp"
#include "recent_files.hpp"
#include "theme.hpp"
#include "update_ui.hpp"
#include "open_url.hpp"
#include "zedit/core/file_io.hpp"
#include "zedit/core/version.hpp"

namespace zedit::frontend {

using zedit::core::Editor;
using zedit::core::FileIoError;
using zedit::core::FileTooLargeError;
using zedit::core::Key;
using zedit::core::KeyEvent;
using zedit::core::Mode;

namespace {

// Sorts the current Visual/Visual Line selection's lines if one is
// active, otherwise the whole buffer -- matches gedit's own Tools >
// Sort, which operates on the selection when there is one.
void sort_selection_or_all(Editor& ed, bool reverse) {
  size_t total = ed.buffer().line_count();
  size_t start = 0;
  size_t end = total > 0 ? total - 1 : 0;
  if (ed.mode() == Mode::Visual || ed.mode() == Mode::VisualLine) {
    start = std::min(ed.visual_anchor().line, ed.cursor().line);
    end = std::max(ed.visual_anchor().line, ed.cursor().line);
  }
  ed.sort_lines(start, end, reverse);
}

constexpr const char* kUnsavedCloseTitle = "Unsaved Changes";

// File > Close File on a buffer with unsaved changes. Save is offered only
// when the buffer has a file name (an unnamed one needs Save As... first);
// Discard drops the changes; Cancel (or Escape) keeps everything as it was.
void render_unsaved_close_popup(Editor& ed) {
  const bool named = !ed.filename().empty();
  const char* close_hint = "It has no name yet -- Cancel, then use Save As... to keep it.";
  const float close_bw = named ? dialog_button_shared_width({"Save", "Discard", "Cancel"})
                               : dialog_button_shared_width({"Discard", "Cancel"});
  const int close_n = named ? 3 : 2;
  float close_text = ImGui::CalcTextSize("This file has unsaved changes.").x;
  if (!named) {
    close_text = std::max(close_text, ImGui::CalcTextSize(close_hint).x);
  }
  prepare_dialog_min_width(kUnsavedCloseTitle,
                           std::max(dialog_button_row_width(close_n, close_bw), close_text));
  if (!ImGui::BeginPopupModal(kUnsavedCloseTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  ImGui::Text("This file has unsaved changes.");
  if (!named) {
    ImGui::TextDisabled("%s", close_hint);
  }
  ImGui::Spacing();
  ensure_dialog_min_width(std::max(dialog_button_row_width(close_n, close_bw), close_text));
  if (named) {
    if (dialog_button("Save", close_bw)) {
      try {
        ed.save();
        ed.close_buffer();
      } catch (const FileIoError& e) {
        // Save failed: leave the buffer open and unchanged, and say why.
        ed.report_error(e.what());
      }
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
  }
  if (dialog_button("Discard", close_bw)) {
    ed.discard_buffer();
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (dialog_button("Cancel", close_bw) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void about_popup(ImTextureID icon_texture) {
  const float about_bw = dialog_button_width("Close");
  const std::string about_line =
      std::string("zedit ") + zedit::core::version_string() + " -- a modal text editor";
  const float about_text = std::max(
      ImGui::CalcTextSize(about_line.c_str()).x,
      ImGui::CalcTextSize("gedit-style chrome, neovim-style keyboard-driven editing").x);
  prepare_dialog_min_width("About zedit", std::max(about_bw, about_text));
  if (!ImGui::BeginPopupModal("About zedit", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  if (icon_texture != ImTextureID()) {
    ImGui::Image(icon_texture, ImVec2(80.0f, 80.0f));
    ImGui::SameLine();
  }
  ImGui::BeginGroup();
  ImGui::Text("zedit %s -- a modal text editor", zedit::core::version_string());
  ImGui::Text("gedit-style chrome, neovim-style keyboard-driven editing");
  ImGui::EndGroup();
  ImGui::Separator();
  if (dialog_button("Close", about_bw) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

}  // namespace

void render_menu_bar(Editor& ed, ImTextureID icon_texture, bool& word_wrap,
                      bool& show_whitespace, UpdateUi& update_ui) {
  bool open_requested = false;
  bool save_as_requested = false;
  bool about_requested = false;
  bool find_replace_requested = false;
  bool find_file_requested = false;
  bool compare_with_requested = false;
  bool close_confirm_requested = false;
  // Ctrl+Shift+P, guarded so it can't stack a second popup on top of one
  // already open (unlike a MenuItem click, a raw keyboard check isn't
  // blocked by ImGui's own modal-interaction gating).
  bool any_popup_open =
      ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
  bool command_palette_requested =
      !any_popup_open && ImGui::IsKeyDown(ImGuiMod_Ctrl) && ImGui::IsKeyDown(ImGuiMod_Shift) &&
      ImGui::IsKeyPressed(ImGuiKey_P, false);

  if (ImGui::BeginMainMenuBar()) {
    if (ImGui::BeginMenu("File")) {
      // new_buffer(), not open_buffer(""): the latter just switches back to
      // the existing unnamed buffer, so New did nothing while one was open.
      if (ImGui::MenuItem("New")) {
        ed.new_buffer();
      }
      if (ImGui::MenuItem("Open...")) {
        open_requested = true;
      }
      if (ImGui::MenuItem("Find File...")) {
        find_file_requested = true;
      }
      if (ImGui::MenuItem("Save", "Ctrl+S")) {
        try {
          ed.save();
        } catch (const FileIoError& e) {
          ed.report_error(e.what());
        }
      }
      if (ImGui::MenuItem("Save As...")) {
        save_as_requested = true;
      }
      ImGui::Separator();
      // A dirty buffer asks first (Save / Discard / Cancel) rather than
      // greying the item out, which left no way to close a buffer you
      // didn't want to save.
      if (ImGui::MenuItem("Close File", ":bd")) {
        if (ed.dirty()) {
          close_confirm_requested = true;
        } else {
          ed.close_buffer();
        }
      }
      ImGui::Separator();
      // Recent Files sits at the bottom so its popup doesn't cover Save/Save As
      // while the pointer moves down the menu.
      if (ImGui::BeginMenu("Recent Files")) {
        std::vector<std::string> recents = load_recent_files();
        if (recents.empty()) {
          ImGui::TextDisabled("(none)");
        } else {
          for (const std::string& path : recents) {
            if (ImGui::MenuItem(path.c_str())) {
              try {
                ed.open_buffer(path);
              } catch (const FileTooLargeError&) {
                // No error-display surface on a plain menu item -- the
                // status line/last_error() path (used by :e) isn't
                // reachable from here, so this just silently declines.
              }
            }
          }
        }
        ImGui::EndMenu();
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Quit")) {
        ed.ask_quit();  // prompts if any buffer has unsaved changes
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
      // Paste is enabled exactly when the paste itself would insert
      // something: Editor::can_paste() asks the same clipboard read (and
      // plain-text conversion of HTML/RTF-only copies) that Ctrl-P/Ctrl-V
      // use. Checked once each time the menu opens, like a native menu's
      // item validation, rather than hitting the system clipboard (an X11
      // round trip on Linux) every frame the menu stays open.
      static bool paste_enabled = true;
      if (ImGui::IsWindowAppearing()) {
        paste_enabled = ed.can_paste();
      }
      if (ImGui::MenuItem("Undo", "u")) {
        ed.undo();
      }
      if (ImGui::MenuItem("Redo", "Ctrl+R")) {
        ed.redo();
      }
      ImGui::Separator();
      // Reuses the exact same key-event path the real
      // Ctrl+C/Ctrl+X/Ctrl+P/Ctrl+A shortcuts go through, rather than
      // duplicating their logic (which lives in ModeStateMachine, not
      // on Editor directly) here.
      if (ImGui::MenuItem("Cut", "Ctrl+X")) {
        ed.handle_key(KeyEvent{Key::CtrlX, 0});
      }
      if (ImGui::MenuItem("Copy", "Ctrl+C")) {
        ed.handle_key(KeyEvent{Key::CtrlC, 0});
      }
      if (ImGui::MenuItem("Paste", "Ctrl+P", false, paste_enabled)) {
        ed.handle_key(KeyEvent{Key::CtrlP, 0});
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Select All", "Ctrl+A")) {
        ed.handle_key(KeyEvent{Key::CtrlA, 0});
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Find and Replace...")) {
        find_replace_requested = true;
      }
      if (ImGui::MenuItem("Command Palette...", "Ctrl+Shift+P")) {
        command_palette_requested = true;
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
      if (ImGui::MenuItem("Split Horizontal", ":sp")) {
        ed.split_horizontal();
      }
      if (ImGui::MenuItem("Split Vertical", ":vsp")) {
        ed.split_vertical();
      }
      if (ImGui::MenuItem("Close Window", ":close")) {
        ed.close_window();
      }
      if (ImGui::MenuItem("Next Window", "Ctrl+W")) {
        ed.next_window();
      }
      ImGui::Separator();
      ImGui::MenuItem("Word Wrap", nullptr, &word_wrap);
      ImGui::MenuItem("Show Whitespace", nullptr, &show_whitespace);
      ImGui::Separator();
      // MenuItem flips *p_selected itself and returns true on click, so
      // by the time this branch runs, vi_mode already holds the new
      // target value -- just apply it. Framed as "Vi Mode" (checked =
      // vim's modal grammar, the default) rather than "Gedit Mode" so the
      // checkbox reads naturally either way it's toggled.
      bool vi_mode = (ed.editing_style() == zedit::core::EditingStyle::Vim);
      if (ImGui::MenuItem("Vi Mode", nullptr, &vi_mode)) {
        ed.set_editing_style(vi_mode ? zedit::core::EditingStyle::Vim
                                      : zedit::core::EditingStyle::Gedit);
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Tools")) {
      // Sorts the active Visual/Visual Line selection's lines if there is
      // one, otherwise the whole buffer -- see sort_selection_or_all().
      if (ImGui::MenuItem("Sort Lines (A-Z)")) {
        sort_selection_or_all(ed, /*reverse=*/false);
      }
      if (ImGui::MenuItem("Sort Lines (Z-A)")) {
        sort_selection_or_all(ed, /*reverse=*/true);
      }
      ImGui::Separator();
      // Browses the directory tree (see render_compare_with_popup()) to
      // pick any file, not just already-open buffers, and diffs it
      // against the current window; Editor::diff_with() opens the file
      // first if it isn't already a buffer, so this needs no new core
      // logic either.
      if (ImGui::MenuItem("Compare With...")) {
        compare_with_requested = true;
      }
      const bool diffing = ed.is_diffing();
      const bool vim_style = (ed.editing_style() == zedit::core::EditingStyle::Vim);
#ifdef __APPLE__
      const char* next_shortcut = vim_style ? "]c" : "Option+Down";
      const char* prev_shortcut = vim_style ? "[c" : "Option+Up";
#else
      const char* next_shortcut = vim_style ? "]c" : "Alt+Down";
      const char* prev_shortcut = vim_style ? "[c" : "Alt+Up";
#endif
      if (ImGui::MenuItem("Next Change", next_shortcut, false, diffing)) {
        ed.next_diff_hunk(1);
      }
      if (ImGui::MenuItem("Previous Change", prev_shortcut, false, diffing)) {
        ed.prev_diff_hunk(1);
      }
      if (ImGui::MenuItem("Refresh Diff", ":diffupdate", false, diffing)) {
        ed.diff_update();
      }
      bool sync_scroll = ed.diff_sync_scroll();
      if (ImGui::MenuItem("Synchronized Scrolling", ":diffsync", &sync_scroll, diffing)) {
        ed.set_diff_sync_scroll(sync_scroll);
      }
      if (ImGui::MenuItem("Exit Compare", ":diffoff", false, diffing)) {
        ed.diff_off();
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
      if (ImGui::MenuItem("About zedit")) {
        about_requested = true;
      }
      ImGui::Separator();
      update_ui.render_help_menu_items();
      ImGui::EndMenu();
    }

    // A rule along the bottom edge in the theme's border color, so the bar
    // is separated from the near-black editor below it.
    ImVec2 bar_pos = ImGui::GetWindowPos();
    ImVec2 bar_size = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(bar_pos.x, bar_pos.y + bar_size.y - 1.0f),
                                        ImVec2(bar_pos.x + bar_size.x, bar_pos.y + bar_size.y - 1.0f),
                                        border_color());
    ImGui::EndMainMenuBar();
  }

  if (command_palette_requested) {
    ImGui::OpenPopup("Command Palette");
  }

  // Built fresh each frame (cheap: a few dozen small structs) rather
  // than cached, so a command's captured state (e.g. word_wrap's current
  // value) is never stale. Each entry's action reuses the exact same
  // code path its menu item above already runs -- for the ones that open
  // another popup (Open..., Save As..., Find File..., Compare With...,
  // Find and Replace...), that means setting the same local "requested"
  // bool, letting the "if ([x]_requested) OpenPopup(...)" checks below
  // handle it uniformly rather than duplicating popup-opening logic here.
  // Crucially, this whole block -- and the resulting action() call --
  // must run *before* those checks, not after: a command confirmed this
  // frame needs its "requested" bool set in time for this same frame's
  // check to see it, or the OpenPopup call is missed entirely (the bool
  // gets reset to false at the top of next frame regardless).
  std::vector<Command> commands = {
      {"New", "", [&ed] { ed.new_buffer(); }},
      {"Open...", "", [&open_requested] { open_requested = true; }},
      {"Find File...", "", [&find_file_requested] { find_file_requested = true; }},
      {"Save", "Ctrl+S",
       [&ed] {
         try {
           ed.save();
         } catch (const FileIoError& e) {
           ed.report_error(e.what());
         }
       }},
      {"Save As...", "", [&save_as_requested] { save_as_requested = true; }},
      {"Quit", "", [&ed] { ed.ask_quit(); }},
      {"Undo", "u", [&ed] { ed.undo(); }},
      {"Redo", "Ctrl+R", [&ed] { ed.redo(); }},
      {"Cut", "Ctrl+X", [&ed] { ed.handle_key(KeyEvent{Key::CtrlX, 0}); }},
      {"Copy", "Ctrl+C", [&ed] { ed.handle_key(KeyEvent{Key::CtrlC, 0}); }},
      {"Paste", "Ctrl+P", [&ed] { ed.handle_key(KeyEvent{Key::CtrlP, 0}); }},
      {"Select All", "Ctrl+A", [&ed] { ed.handle_key(KeyEvent{Key::CtrlA, 0}); }},
      {"Find and Replace...", "",
       [&find_replace_requested] { find_replace_requested = true; }},
      {"Split Horizontal", ":sp", [&ed] { ed.split_horizontal(); }},
      {"Split Vertical", ":vsp", [&ed] { ed.split_vertical(); }},
      {"Close Window", ":close", [&ed] { ed.close_window(); }},
      {"Next Window", "Ctrl+W", [&ed] { ed.next_window(); }},
      {"Toggle Word Wrap", "", [&word_wrap] { word_wrap = !word_wrap; }},
      {"Toggle Show Whitespace", "",
       [&show_whitespace] { show_whitespace = !show_whitespace; }},
      {"Sort Lines (A-Z)", "", [&ed] { sort_selection_or_all(ed, /*reverse=*/false); }},
      {"Sort Lines (Z-A)", "", [&ed] { sort_selection_or_all(ed, /*reverse=*/true); }},
      {"Compare With...", "",
       [&compare_with_requested] { compare_with_requested = true; }},
      {"Next Change", "]c", [&ed] { ed.next_diff_hunk(1); }},
      {"Previous Change", "[c", [&ed] { ed.prev_diff_hunk(1); }},
      {"Refresh Diff", ":diffupdate", [&ed] { ed.diff_update(); }},
      {"Toggle Synchronized Scrolling", ":diffsync", [&ed] { ed.toggle_diff_sync_scroll(); }},
      {"Exit Compare", ":diffoff", [&ed] { ed.diff_off(); }},
      {"About zedit", "", [&about_requested] { about_requested = true; }},
      {"Check for Updates", "",
       [&update_ui] { update_ui.check_now(); }},
  };
  if (std::function<void()> action = render_command_palette_popup(commands)) {
    action();
  }

  if (open_requested) {
    ImGui::OpenPopup("Open File");
  }
  if (save_as_requested) {
    ImGui::OpenPopup("Save As");
  }
  if (about_requested) {
    ImGui::OpenPopup("About zedit");
  }
  if (find_replace_requested) {
    ImGui::OpenPopup("Find and Replace");
  }
  if (find_file_requested) {
    ImGui::OpenPopup("Find File");
  }
  if (compare_with_requested) {
    ImGui::OpenPopup("Compare With");
  }
  if (close_confirm_requested) {
    ImGui::OpenPopup(kUnsavedCloseTitle);
  }
  render_open_file_popup(ed);
  render_save_as_popup(ed);
  about_popup(icon_texture);
  render_find_replace_popup(ed);
  render_find_file_popup(ed);
  render_compare_with_popup(ed);
  render_unsaved_close_popup(ed);
}

}  // namespace zedit::frontend

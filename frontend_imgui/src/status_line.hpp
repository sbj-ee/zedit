#pragma once

#include <string>

#include "zedit/core/editor.hpp"

namespace zedit::frontend {

// What the status line should show for the current editor state. Isolated
// from ImGui so tests can check the labels and theme keys without a window.
struct StatusLineModel {
  // True only when vi keybindings are on (EditingStyle::Vim).
  bool vi_badge = false;
  // Mode badge text, e.g. "NORMAL" or "SELECTION". Empty if none.
  std::string mode_label;
  // zedit.set_color() key for the mode badge's background, when mode_label
  // is set: "mode_normal", "mode_insert", "mode_visual", "mode_visual_line",
  // "mode_command", "mode_search", or "mode_selection".
  std::string mode_color_key;
  // True when the rest of the bar is the ex/search input, not the
  // position/path line (vim's command line takes over the status bar).
  bool input_active = false;
  char input_prefix = 0;
  std::string input;
  // "1:1  1 line  0 words  [No Name]" -- used when !input_active.
  std::string info;
};

StatusLineModel status_line_model(const zedit::core::Editor& ed);

void render_status_line(const zedit::core::Editor& ed);

}  // namespace zedit::frontend

#pragma once

#include <imgui.h>

#include <string>
#include <string_view>
#include <unordered_map>

#include "zedit/core/config.hpp"
#include "zedit/core/highlight.hpp"
#include "zedit/core/lsp.hpp"

namespace zedit::frontend {

ImU32 color_for_token(zedit::core::TokenKind kind);
ImU32 default_text_color();
ImU32 color_for_severity(zedit::core::DiagnosticSeverity severity);
ImU32 whitespace_dot_color();

// Window chrome -- the parts of the window zedit draws itself (as opposed to
// the OS title bar, which an app can't recolor; see docs/window-chrome.md).
// Each is a theme color key, settable with zedit.set_color():
//   "menu_bar"     menu bar background
//   "border"       editor frame, popup and dialog borders, and the rule
//                  under the menu bar
//   "focus_border"    border of the focused pane when the window is split
//   "inactive_border" border of the other panes when the window is split
//   "status_bar"      status line background
//   "vi_badge"        the "VI" keybinding-style badge on the status line
//   "mode_normal", "mode_insert", "mode_visual", "mode_visual_line",
//   "mode_command", "mode_search"
//                     backgrounds of the mode badge (vi style)
//   "mode_selection"  background of the "SELECTION" badge (gedit style)
ImU32 menu_bar_color();
ImU32 border_color();
ImU32 focus_border_color();
ImU32 inactive_border_color();
ImU32 status_bar_color();

// Looks up a theme color by the same name zedit.set_color() uses, falling
// back to the built-in default (or the "text" default if the name is unknown).
ImU32 theme_color(std::string_view name);

// Same as theme_color(), with the alpha channel replaced by `alpha` (for
// translucent diff row washes such as "diff_add" and "diff_delete").
ImU32 theme_color_with_alpha(std::string_view name, uint8_t alpha);

// Light or dark text chosen for contrast against `background`.
ImU32 contrasting_text_color(ImU32 background);

// Pushes the chrome colors above into an ImGui style (ImGuiCol_MenuBarBg and
// ImGuiCol_Border). Call after ImGui::StyleColorsDark() and
// apply_color_overrides().
void apply_chrome_style(ImGuiStyle& style);

// Drops every override applied by apply_color_overrides() -- for tests.
void clear_color_overrides();

// Applied on top of the built-in defaults, keyed by the same names as the
// zedit.set_color() Lua API: "text", "whitespace", each TokenKind's
// lowercase name (comment/string/number/keyword/type/function/variable/
// constant), and each DiagnosticSeverity's lowercase name (error/warning/
// information/hint). Unrecognized names are stored but never consulted by
// anything, i.e. silently inert -- see the config's lack of name
// validation for why.
void apply_color_overrides(const std::unordered_map<std::string, zedit::core::RgbColor>& colors);

}  // namespace zedit::frontend

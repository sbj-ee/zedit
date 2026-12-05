#pragma once

#include <imgui.h>

#include <string>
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
ImU32 menu_bar_color();
ImU32 border_color();
ImU32 focus_border_color();
ImU32 inactive_border_color();
ImU32 status_bar_color();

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

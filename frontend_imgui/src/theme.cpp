#include "theme.hpp"

#include <string_view>

namespace zedit::frontend {

using zedit::core::DiagnosticSeverity;
using zedit::core::RgbColor;
using zedit::core::TokenKind;

namespace {

std::unordered_map<std::string, ImU32> g_overrides;

std::string_view name_for_token(TokenKind kind) {
  switch (kind) {
    case TokenKind::Comment:
      return "comment";
    case TokenKind::String:
      return "string";
    case TokenKind::Number:
      return "number";
    case TokenKind::Keyword:
      return "keyword";
    case TokenKind::Type:
      return "type";
    case TokenKind::Function:
      return "function";
    case TokenKind::Variable:
      return "variable";
    case TokenKind::Operator:
    case TokenKind::Punctuation:
      return "text";
    case TokenKind::Constant:
      return "constant";
    case TokenKind::None:
      return "text";
  }
  return "text";
}

std::string_view name_for_severity(DiagnosticSeverity severity) {
  switch (severity) {
    case DiagnosticSeverity::Error:
      return "error";
    case DiagnosticSeverity::Warning:
      return "warning";
    case DiagnosticSeverity::Information:
      return "information";
    case DiagnosticSeverity::Hint:
      return "hint";
  }
  return "error";
}

ImU32 default_for_name(std::string_view name) {
  if (name == "comment") return IM_COL32(106, 153, 85, 255);
  if (name == "string") return IM_COL32(206, 145, 120, 255);
  if (name == "number") return IM_COL32(181, 206, 168, 255);
  if (name == "keyword") return IM_COL32(197, 134, 192, 255);
  if (name == "type") return IM_COL32(78, 201, 176, 255);
  if (name == "function") return IM_COL32(220, 220, 170, 255);
  if (name == "variable") return IM_COL32(156, 220, 254, 255);
  if (name == "constant") return IM_COL32(100, 180, 255, 255);
  if (name == "error") return IM_COL32(240, 80, 80, 255);
  if (name == "warning") return IM_COL32(220, 180, 60, 255);
  if (name == "information") return IM_COL32(90, 170, 230, 255);
  if (name == "hint") return IM_COL32(150, 150, 150, 255);
  // Faint on purpose -- a visible-whitespace dot marks a space without
  // competing with the surrounding text for attention the way a
  // full-brightness glyph color would.
  if (name == "whitespace") return IM_COL32(120, 120, 120, 90);
  // Window chrome. The editor background is near-black (about #0f0f0f), and
  // ImGui's stock dark menu bar (#242424) and 50%-alpha border (about #35353c
  // over that) nearly vanish into it. These are a muted zterminal-green
  // family: a dark green-tinted bar and strip, and a mid green frame that
  // reads clearly without competing with the text.
  if (name == "menu_bar") return IM_COL32(36, 64, 48, 255);
  if (name == "border") return IM_COL32(61, 143, 99, 255);
  if (name == "focus_border") return IM_COL32(102, 143, 230, 255);
  // Unfocused panes in a split window: a dim green, well below both "border"
  // and "focus_border", so the focused pane is the one that stands out.
  // Using "border" here made every pane about as bright as the focused one.
  if (name == "inactive_border") return IM_COL32(42, 63, 52, 255);
  if (name == "status_bar") return IM_COL32(30, 52, 40, 255);
  // Status-line badges. The "VI" mark is a slightly brighter green than the
  // status bar, still in the same family. Mode colors are distinct from each
  // other and from the bar so the current mode is obvious at a glance:
  // green for Normal, gold for Insert, blue for Visual, a deeper blue for
  // Visual Line, purple for the command line, and orange for search.
  if (name == "vi_badge") return IM_COL32(42, 90, 64, 255);
  if (name == "mode_normal") return IM_COL32(61, 143, 99, 255);
  if (name == "mode_insert") return IM_COL32(212, 160, 23, 255);
  if (name == "mode_visual") return IM_COL32(102, 143, 230, 255);
  if (name == "mode_visual_line") return IM_COL32(91, 111, 191, 255);
  if (name == "mode_command") return IM_COL32(138, 108, 191, 255);
  if (name == "mode_search") return IM_COL32(196, 132, 58, 255);
  if (name == "mode_selection") return IM_COL32(102, 143, 230, 255);
  // Two-file diff view highlights. Substituted lines use diff_delete on the
  // left and diff_add on the right (no separate diff_change key).
  if (name == "diff_add") return IM_COL32(60, 130, 70, 255);
  if (name == "diff_delete") return IM_COL32(150, 60, 60, 255);
  if (name == "diff_filler") return IM_COL32(21, 32, 26, 255);
  return IM_COL32(220, 220, 220, 255);  // "text" and anything unrecognized
}

ImU32 color_for_name(std::string_view name) {
  auto it = g_overrides.find(std::string(name));
  return it != g_overrides.end() ? it->second : default_for_name(name);
}

}  // namespace

ImU32 default_text_color() { return color_for_name("text"); }

ImU32 color_for_token(TokenKind kind) { return color_for_name(name_for_token(kind)); }

ImU32 color_for_severity(DiagnosticSeverity severity) {
  return color_for_name(name_for_severity(severity));
}

ImU32 whitespace_dot_color() { return color_for_name("whitespace"); }

ImU32 menu_bar_color() { return color_for_name("menu_bar"); }
ImU32 border_color() { return color_for_name("border"); }
ImU32 focus_border_color() { return color_for_name("focus_border"); }
ImU32 inactive_border_color() { return color_for_name("inactive_border"); }
ImU32 status_bar_color() { return color_for_name("status_bar"); }

ImU32 theme_color(std::string_view name) { return color_for_name(name); }

ImU32 theme_color_with_alpha(std::string_view name, uint8_t alpha) {
  ImU32 c = color_for_name(name);
  return (c & ~static_cast<ImU32>(IM_COL32_A_MASK)) |
         (static_cast<ImU32>(alpha) << IM_COL32_A_SHIFT);
}

ImU32 contrasting_text_color(ImU32 background) {
  ImVec4 c = ImGui::ColorConvertU32ToFloat4(background);
  const float lum = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
  // Gold Insert (~0.63, and any similarly bright badge) gets dark text; the
  // others are mid-to-dark and get light text. The cutoff sits well clear of
  // the defaults -- blue Visual/Selection (~0.551) and orange Search (~0.550)
  // must not hinge on float rounding.
  return lum > 0.6f ? IM_COL32(26, 22, 8, 255) : IM_COL32(236, 240, 236, 255);
}

void apply_chrome_style(ImGuiStyle& style) {
  style.Colors[ImGuiCol_MenuBarBg] = ImGui::ColorConvertU32ToFloat4(menu_bar_color());
  style.Colors[ImGuiCol_Border] = ImGui::ColorConvertU32ToFloat4(border_color());
}

void clear_color_overrides() { g_overrides.clear(); }

void apply_color_overrides(const std::unordered_map<std::string, RgbColor>& colors) {
  for (const auto& [name, rgb] : colors) {
    g_overrides[name] = IM_COL32(rgb.r, rgb.g, rgb.b, 255);
  }
}

}  // namespace zedit::frontend

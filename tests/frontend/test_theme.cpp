#include <catch2/catch_test_macros.hpp>
#include <imgui.h>

#include <cmath>
#include <unordered_map>

#include "theme.hpp"
#include "zedit/core/config.hpp"

// Window-chrome theme keys (menu_bar, border, focus_border, inactive_border,
// status_bar): see
// frontend_imgui/src/theme.cpp and docs/window-chrome.md. Headless -- these
// only read ImU32 values and ImGuiStyle, no ImGui context needed.

namespace {

using zedit::core::RgbColor;

// The editor background: ImGui's stock dark WindowBg, which is what the text
// view sits on.
constexpr float kEditorBg = 0.06f;

float luminance(ImU32 color) {
  ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
  return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

struct ClearOverrides {
  ClearOverrides() { zedit::frontend::clear_color_overrides(); }
  ~ClearOverrides() { zedit::frontend::clear_color_overrides(); }
};

}  // namespace

TEST_CASE("chrome defaults are clearly lighter than the editor background", "[theme]") {
  ClearOverrides guard;
  using namespace zedit::frontend;
  // The regression this guards: ImGui's stock menu bar / border sat only a few
  // shades above the near-black editor and blended into it.
  REQUIRE(luminance(menu_bar_color()) > kEditorBg + 0.10f);
  REQUIRE(luminance(border_color()) > kEditorBg + 0.20f);
  REQUIRE(luminance(status_bar_color()) > kEditorBg + 0.08f);
  REQUIRE(luminance(focus_border_color()) > kEditorBg + 0.20f);
  REQUIRE(luminance(inactive_border_color()) > kEditorBg + 0.10f);
  // Borders are opaque, so they don't fade into the background.
  REQUIRE(((border_color() >> IM_COL32_A_SHIFT) & 0xFF) == 255);
}

TEST_CASE("chrome colors can be overridden by their theme keys", "[theme]") {
  ClearOverrides guard;
  using namespace zedit::frontend;
  apply_color_overrides({{"menu_bar", RgbColor{1, 2, 3}},
                         {"border", RgbColor{4, 5, 6}},
                         {"focus_border", RgbColor{7, 8, 9}},
                         {"status_bar", RgbColor{10, 11, 12}},
                         {"inactive_border", RgbColor{13, 14, 15}}});
  REQUIRE(menu_bar_color() == IM_COL32(1, 2, 3, 255));
  REQUIRE(border_color() == IM_COL32(4, 5, 6, 255));
  REQUIRE(focus_border_color() == IM_COL32(7, 8, 9, 255));
  REQUIRE(status_bar_color() == IM_COL32(10, 11, 12, 255));
  REQUIRE(inactive_border_color() == IM_COL32(13, 14, 15, 255));
}

TEST_CASE("in a split window the focused pane's border stands out", "[theme]") {
  ClearOverrides guard;
  using namespace zedit::frontend;
  // The regression this guards: unfocused panes used "border", which is about
  // as bright as "focus_border", so only hue told them apart.
  REQUIRE(luminance(focus_border_color()) > luminance(inactive_border_color()) + 0.25f);
  REQUIRE(luminance(border_color()) > luminance(inactive_border_color()) + 0.15f);
}

TEST_CASE("overriding a syntax color leaves the chrome defaults alone", "[theme]") {
  ClearOverrides guard;
  using namespace zedit::frontend;
  ImU32 before = border_color();
  apply_color_overrides({{"comment", RgbColor{1, 2, 3}}});
  REQUIRE(border_color() == before);
}

TEST_CASE("apply_chrome_style pushes menu_bar and border into the ImGui style", "[theme]") {
  ClearOverrides guard;
  using namespace zedit::frontend;
  apply_color_overrides({{"menu_bar", RgbColor{0x11, 0x22, 0x33}},
                         {"border", RgbColor{0x44, 0x55, 0x66}}});
  ImGuiStyle style;
  apply_chrome_style(style);
  REQUIRE(ImGui::ColorConvertFloat4ToU32(style.Colors[ImGuiCol_MenuBarBg]) ==
          IM_COL32(0x11, 0x22, 0x33, 255));
  REQUIRE(ImGui::ColorConvertFloat4ToU32(style.Colors[ImGuiCol_Border]) ==
          IM_COL32(0x44, 0x55, 0x66, 255));
}

TEST_CASE("config set_color feeds the chrome keys end to end", "[theme][config]") {
  ClearOverrides guard;
  using namespace zedit::frontend;
  auto result = zedit::core::eval_lua(R"(zedit.set_color("border", "#ff8000"))");
  REQUIRE(result.errors.empty());
  apply_color_overrides(result.colors);
  REQUIRE(border_color() == IM_COL32(0xff, 0x80, 0x00, 255));
}

TEST_CASE("diff theme keys have expected defaults and support overrides and alpha washes",
          "[theme][diff]") {
  ClearOverrides guard;
  using namespace zedit::frontend;

  REQUIRE(theme_color("diff_add") == IM_COL32(0x3c, 0x82, 0x46, 255));
  REQUIRE(theme_color("diff_delete") == IM_COL32(0x96, 0x3c, 0x3c, 255));
  REQUIRE(theme_color("diff_filler") == IM_COL32(0x15, 0x20, 0x1a, 255));
  REQUIRE(theme_color_with_alpha("diff_add", 90) == IM_COL32(0x3c, 0x82, 0x46, 90));

  apply_color_overrides({{"diff_add", RgbColor{0x10, 0x20, 0x30}},
                         {"diff_delete", RgbColor{0x40, 0x50, 0x60}},
                         {"diff_filler", RgbColor{0x70, 0x80, 0x90}}});
  REQUIRE(theme_color("diff_add") == IM_COL32(0x10, 0x20, 0x30, 255));
  REQUIRE(theme_color("diff_delete") == IM_COL32(0x40, 0x50, 0x60, 255));
  REQUIRE(theme_color("diff_filler") == IM_COL32(0x70, 0x80, 0x90, 255));
  REQUIRE(theme_color_with_alpha("diff_delete", 90) == IM_COL32(0x40, 0x50, 0x60, 90));
}

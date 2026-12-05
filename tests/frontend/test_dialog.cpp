#include <catch2/catch_test_macros.hpp>
#include <imgui.h>

#include "dialog.hpp"

// Headless -- a real ImGui context with no window or renderer, so
// CalcTextSize and style padding are available. See test_update_service.cpp.

namespace {

struct HeadlessImGui {
  HeadlessImGui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280, 800);
    unsigned char* pixels = nullptr;
    int w = 0;
    int h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
  }
  ~HeadlessImGui() { ImGui::DestroyContext(); }

  void begin_frame() {
    ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
  }
  void end_frame() { ImGui::Render(); }
};

}  // namespace

TEST_CASE("dialog_button_width is the label plus frame padding on both sides", "[dialog]") {
  HeadlessImGui g;
  g.begin_frame();
  const char* label = "Discard All & Quit";
  const float expected =
      ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
  REQUIRE(zedit::frontend::dialog_button_width(label) == expected);
  g.end_frame();
}

TEST_CASE("dialog_button_shared_width is the max of the labels in the row", "[dialog]") {
  HeadlessImGui g;
  g.begin_frame();
  const float save = zedit::frontend::dialog_button_width("Save");
  const float discard = zedit::frontend::dialog_button_width("Discard All & Quit");
  const float cancel = zedit::frontend::dialog_button_width("Cancel");
  const float shared = zedit::frontend::dialog_button_shared_width(
      {"Save", "Don't Save", "Discard All & Quit", "Cancel"});
  REQUIRE(shared == discard);
  REQUIRE(shared > save);
  REQUIRE(shared > cancel);
  const float row = zedit::frontend::dialog_button_row_width(4, shared);
  REQUIRE(row == shared * 4.0f + ImGui::GetStyle().ItemSpacing.x * 3.0f);
  g.end_frame();
}

TEST_CASE("at zedit's 18px font the old 150-pixel cap clips Discard All & Quit", "[dialog]") {
  HeadlessImGui g;
  // ImGui's built-in font is 13px; zedit loads a monospace at 18px (main.cpp).
  // Scaling the default font to that size reproduces the reported clip.
  ImGui::GetIO().FontGlobalScale = 18.0f / 13.0f;
  g.begin_frame();
  const float w = zedit::frontend::dialog_button_width("Discard All & Quit");
  REQUIRE(w > 150.0f);
  REQUIRE(w == ImGui::CalcTextSize("Discard All & Quit").x +
                   ImGui::GetStyle().FramePadding.x * 2.0f);
  g.end_frame();
}

TEST_CASE("dialog button widths grow with the font, so a large size still fits", "[dialog]") {
  HeadlessImGui g;
  ImGui::GetIO().FontGlobalScale = 1.0f;
  g.begin_frame();
  const float at_default = zedit::frontend::dialog_button_width("Discard All & Quit");
  g.end_frame();

  ImGui::GetIO().FontGlobalScale = 2.0f;
  g.begin_frame();
  const float at_double = zedit::frontend::dialog_button_width("Discard All & Quit");
  REQUIRE(at_double > at_default);
  REQUIRE(at_double == ImGui::CalcTextSize("Discard All & Quit").x +
                           ImGui::GetStyle().FramePadding.x * 2.0f);
  g.end_frame();
}

TEST_CASE("dialog_button never uses a width narrower than the label", "[dialog]") {
  HeadlessImGui g;
  g.begin_frame();
  ImGui::Begin("t", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
  const float need = zedit::frontend::dialog_button_width("Discard All & Quit");
  // Passing the old 150-pixel cap must not shrink the button below the text.
  (void)zedit::frontend::dialog_button("Discard All & Quit", 150.0f);
  const ImVec2 size = ImGui::GetItemRectSize();
  REQUIRE(size.x >= need);
  ImGui::End();
  g.end_frame();
}

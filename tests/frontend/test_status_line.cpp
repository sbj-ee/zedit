#include <catch2/catch_test_macros.hpp>
#include <imgui.h>

#include <cmath>
#include <string_view>

#include "status_line.hpp"
#include "theme.hpp"
#include "zedit/core/config.hpp"
#include "zedit/core/editor.hpp"

using zedit::core::Cursor;
using zedit::core::Editor;
using zedit::core::EditingStyle;
using zedit::core::Key;
using zedit::core::KeyEvent;
using zedit::core::Mode;
using zedit::frontend::StatusLineModel;
using zedit::frontend::status_line_model;
using zedit::frontend::theme_color;
using zedit::frontend::contrasting_text_color;

namespace {

void press(Editor& ed, Key key) { ed.handle_key(KeyEvent{key, 0}); }
void type_char(Editor& ed, char c) { ed.handle_key(KeyEvent{Key::Char, c}); }

float luminance(ImU32 color) {
  ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
  return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

}  // namespace

TEST_CASE("default (vi) Normal mode shows a VI badge and NORMAL", "[status-line]") {
  Editor ed;
  REQUIRE(ed.editing_style() == EditingStyle::Vim);
  REQUIRE(ed.mode() == Mode::Normal);
  StatusLineModel m = status_line_model(ed);
  REQUIRE(m.vi_badge);
  REQUIRE(m.mode_label == "NORMAL");
  REQUIRE(m.mode_color_key == "mode_normal");
  REQUIRE_FALSE(m.input_active);
  REQUIRE(m.info.find("1:1") != std::string::npos);
  REQUIRE(m.info.find("1 line") != std::string::npos);
  REQUIRE(m.info.find("0 words") != std::string::npos);
  REQUIRE(m.info.find("[No Name]") != std::string::npos);
}

TEST_CASE("vi Insert / Visual / Visual Line / Command / Search badges", "[status-line]") {
  SECTION("INSERT") {
    Editor ed;
    type_char(ed, 'i');
    REQUIRE(ed.mode() == Mode::Insert);
    StatusLineModel m = status_line_model(ed);
    REQUIRE(m.vi_badge);
    REQUIRE(m.mode_label == "INSERT");
    REQUIRE(m.mode_color_key == "mode_insert");
    REQUIRE(m.info.find("[No Name]") != std::string::npos);
  }
  SECTION("VISUAL") {
    Editor ed;
    type_char(ed, 'i');
    type_char(ed, 'x');
    press(ed, Key::Escape);
    type_char(ed, 'v');
    REQUIRE(ed.mode() == Mode::Visual);
    StatusLineModel m = status_line_model(ed);
    REQUIRE(m.vi_badge);
    REQUIRE(m.mode_label == "VISUAL");
    REQUIRE(m.mode_color_key == "mode_visual");
  }
  SECTION("VISUAL LINE") {
    Editor ed;
    type_char(ed, 'i');
    type_char(ed, 'x');
    press(ed, Key::Escape);
    type_char(ed, 'V');
    REQUIRE(ed.mode() == Mode::VisualLine);
    StatusLineModel m = status_line_model(ed);
    REQUIRE(m.vi_badge);
    REQUIRE(m.mode_label == "VISUAL LINE");
    REQUIRE(m.mode_color_key == "mode_visual_line");
  }
  SECTION("COMMAND") {
    Editor ed;
    type_char(ed, ':');
    type_char(ed, 'w');
    REQUIRE(ed.mode() == Mode::CommandLine);
    StatusLineModel m = status_line_model(ed);
    REQUIRE(m.vi_badge);
    REQUIRE(m.mode_label == "COMMAND");
    REQUIRE(m.mode_color_key == "mode_command");
    REQUIRE(m.input_active);
    REQUIRE(m.input_prefix == ':');
    REQUIRE(m.input == "w");
    REQUIRE(m.info.empty());
  }
  SECTION("SEARCH") {
    Editor ed;
    type_char(ed, '/');
    type_char(ed, 'a');
    REQUIRE(ed.mode() == Mode::Search);
    StatusLineModel m = status_line_model(ed);
    REQUIRE(m.vi_badge);
    REQUIRE(m.mode_label == "SEARCH");
    REQUIRE(m.mode_color_key == "mode_search");
    REQUIRE(m.input_active);
    REQUIRE(m.input_prefix == '/');
    REQUIRE(m.input == "a");
  }
}

TEST_CASE("gedit style shows no VI badge and no permanent mode label", "[status-line]") {
  Editor ed;
  ed.set_editing_style(EditingStyle::Gedit);
  REQUIRE(ed.mode() == Mode::Insert);
  StatusLineModel m = status_line_model(ed);
  REQUIRE_FALSE(m.vi_badge);
  REQUIRE(m.mode_label.empty());
  REQUIRE(m.mode_color_key.empty());
  REQUIRE_FALSE(m.input_active);
  REQUIRE(m.info.find("1:1") != std::string::npos);
  REQUIRE(m.info.find("[No Name]") != std::string::npos);
}

TEST_CASE("gedit style shows a SELECTION badge during a selection, still without VI",
          "[status-line]") {
  Editor ed;
  ed.set_editing_style(EditingStyle::Gedit);
  type_char(ed, 'a');
  type_char(ed, 'b');
  ed.set_cursor(Cursor{0, 0});
  press(ed, Key::ShiftRight);
  REQUIRE(ed.mode() == Mode::Visual);
  StatusLineModel m = status_line_model(ed);
  REQUIRE_FALSE(m.vi_badge);
  REQUIRE(m.mode_label == "SELECTION");
  REQUIRE(m.mode_color_key == "mode_selection");
  REQUIRE(m.info.find("[No Name]") != std::string::npos);
}

TEST_CASE("mode badge colors are distinct, themable, and readable", "[status-line][theme]") {
  zedit::frontend::clear_color_overrides();
  using zedit::frontend::theme_color;
  const ImU32 bar = theme_color("status_bar");
  const char* keys[] = {"vi_badge",      "mode_normal", "mode_insert",   "mode_visual",
                        "mode_visual_line", "mode_command", "mode_search", "mode_selection"};
  for (const char* key : keys) {
    INFO(key);
    ImU32 bg = theme_color(key);
    REQUIRE(((bg >> IM_COL32_A_SHIFT) & 0xFF) == 255);
    // Every badge is visibly different from the status bar itself.
    REQUIRE(std::abs(luminance(bg) - luminance(bar)) > 0.05f);
    ImU32 fg = contrasting_text_color(bg);
    REQUIRE(std::abs(luminance(fg) - luminance(bg)) > 0.35f);
  }
  // Only the gold Insert badge gets dark text, as documented; every other
  // default badge gets light text.
  for (const char* key : keys) {
    INFO(key);
    const bool dark_text = luminance(contrasting_text_color(theme_color(key))) < 0.5f;
    REQUIRE(dark_text == (std::string_view(key) == "mode_insert"));
  }
  // Insert (gold) is clearly brighter than Normal (green).
  REQUIRE(luminance(theme_color("mode_insert")) > luminance(theme_color("mode_normal")));
  // Visual and Visual Line are both in the blue family but not the same.
  REQUIRE(theme_color("mode_visual") != theme_color("mode_visual_line"));

  zedit::frontend::apply_color_overrides({{"vi_badge", zedit::core::RgbColor{1, 2, 3}},
                         {"mode_insert", zedit::core::RgbColor{4, 5, 6}}});
  REQUIRE(theme_color("vi_badge") == IM_COL32(1, 2, 3, 255));
  REQUIRE(theme_color("mode_insert") == IM_COL32(4, 5, 6, 255));
  // Other mode colors stay at their defaults.
  REQUIRE(theme_color("mode_normal") == IM_COL32(61, 143, 99, 255));
  zedit::frontend::clear_color_overrides();
}

TEST_CASE("status info reports a dirty named file", "[status-line]") {
  Editor ed;
  type_char(ed, 'i');
  type_char(ed, 'x');
  ed.set_filename("notes.txt");
  StatusLineModel m = status_line_model(ed);
  REQUIRE(m.info.find("notes.txt") != std::string::npos);
  REQUIRE(m.info.find("[+]") != std::string::npos);
  REQUIRE(m.info.find("1 word") != std::string::npos);
}

TEST_CASE("word count follows edits, undo, and separate buffers", "[status-line]") {
  auto info = [](const Editor& e) { return status_line_model(e).info; };
  Editor ed;
  REQUIRE(info(ed).find("0 words") != std::string::npos);
  type_char(ed, 'i');
  for (char c : std::string("one two")) type_char(ed, c);
  REQUIRE(info(ed).find("2 words") != std::string::npos);
  // Asking again without an edit gives the same (cached) answer.
  REQUIRE(info(ed).find("2 words") != std::string::npos);
  for (char c : std::string(" three")) type_char(ed, c);
  REQUIRE(info(ed).find("3 words") != std::string::npos);
  press(ed, Key::Escape);
  type_char(ed, 'u');
  REQUIRE(info(ed).find("0 words") != std::string::npos);

  // A different editor's buffer must not reuse the first one's count.
  Editor other;
  type_char(other, 'i');
  type_char(other, 'x');
  REQUIRE(info(other).find("1 word") != std::string::npos);
  REQUIRE(info(ed).find("0 words") != std::string::npos);
}

TEST_CASE("word count is per buffer when switching buffers in one editor", "[status-line]") {
  auto info = [](const Editor& e) { return status_line_model(e).info; };
  auto type_text = [](Editor& e, const std::string& text) {
    press(e, Key::Escape);
    type_char(e, 'i');
    for (char c : text) type_char(e, c);
    press(e, Key::Escape);
  };
  Editor ed;
  type_text(ed, "one two");
  ed.new_buffer();
  REQUIRE(ed.buffer_count() == 2);
  REQUIRE(ed.current_buffer_index() == 1);
  REQUIRE(info(ed).find("0 words") != std::string::npos);
  type_text(ed, "a b c");
  REQUIRE(info(ed).find("3 words") != std::string::npos);

  ed.switch_to_buffer(0);
  REQUIRE(info(ed).find("2 words") != std::string::npos);
  ed.switch_to_buffer(1);
  REQUIRE(info(ed).find("3 words") != std::string::npos);
  ed.prev_buffer();
  REQUIRE(info(ed).find("2 words") != std::string::npos);
}

#include "cli.hpp"
#include "zedit/core/file_io.hpp"

TEST_CASE("status line shows Diff (stale) after editing a compared buffer until refresh",
          "[status-line][diff]") {
  std::string path_b = "/tmp/zedit_test_status_diff_b.txt";
  zedit::core::write_file(path_b, "hello\nworld");

  Editor ed;
  ed.buffer() = zedit::core::PieceTable(std::string("hello\nworld"));
  ed.diff_with(path_b);
  ed.set_current_window(0);

  REQUIRE(status_line_model(ed).info.find("Diff (stale)") == std::string::npos);

  type_char(ed, 'x');
  REQUIRE(status_line_model(ed).info.find("Diff (stale)") != std::string::npos);

  ed.diff_update();
  REQUIRE(status_line_model(ed).info.find("Diff (stale)") == std::string::npos);
}

TEST_CASE("CLI argument parser handles -d / --diff and rejects incomplete invocations", "[cli]") {
  using zedit::frontend::parse_cli_args;

  {
    const char* argv[] = {"ze"};
    auto args = parse_cli_args(1, argv);
    REQUIRE(args.error.empty());
    REQUIRE_FALSE(args.diff_mode);
    REQUIRE(args.file_a.empty());
  }
  {
    const char* argv[] = {"ze", "foo.cpp"};
    auto args = parse_cli_args(2, argv);
    REQUIRE(args.error.empty());
    REQUIRE_FALSE(args.diff_mode);
    REQUIRE(args.file_a == "foo.cpp");
  }
  {
    const char* argv[] = {"ze", "-d", "a.txt", "b.txt"};
    auto args = parse_cli_args(4, argv);
    REQUIRE(args.error.empty());
    REQUIRE(args.diff_mode);
    REQUIRE(args.file_a == "a.txt");
    REQUIRE(args.file_b == "b.txt");
  }
  {
    const char* argv[] = {"ze", "--diff", "a.txt", "b.txt"};
    auto args = parse_cli_args(4, argv);
    REQUIRE(args.error.empty());
    REQUIRE(args.diff_mode);
    REQUIRE(args.file_a == "a.txt");
    REQUIRE(args.file_b == "b.txt");
  }
  {
    const char* argv[] = {"ze", "-d"};
    auto args = parse_cli_args(2, argv);
    REQUIRE_FALSE(args.error.empty());
  }
  {
    const char* argv[] = {"ze", "-d", "only_one.txt"};
    auto args = parse_cli_args(3, argv);
    REQUIRE_FALSE(args.error.empty());
  }
  {
    const char* argv[] = {"ze", "-d", "a.txt", "b.txt", "c.txt"};
    auto args = parse_cli_args(5, argv);
    REQUIRE_FALSE(args.error.empty());
  }
}

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

#include "zedit/core/editor.hpp"
#include "zedit/core/file_io.hpp"

using zedit::core::DiffLineStatus;
using zedit::core::Editor;
using zedit::core::Key;
using zedit::core::KeyEvent;
using zedit::core::PieceTable;
using zedit::core::SplitLayout;

namespace {

void press(Editor& ed, Key key) { ed.handle_key(KeyEvent{key, 0}); }

void feed(Editor& ed, std::string_view keys) {
  for (char c : keys) {
    KeyEvent ev;
    if (c == '\x1b') {
      ev.key = Key::Escape;
    } else if (c == '\n') {
      ev.key = Key::Enter;
    } else {
      ev.key = Key::Char;
      ev.ch = c;
    }
    ed.handle_key(ev);
  }
}

}  // namespace

TEST_CASE("diff_with splits vertically and marks the pair for diffing", "[diff][windows]") {
  std::string path = "/tmp/zedit_test_diff_other.txt";
  zedit::core::write_file(path, "a\nx\nc");

  Editor ed;
  ed.buffer() = PieceTable(std::string("a\nb\nc"));
  REQUIRE_FALSE(ed.is_diffing());

  ed.diff_with(path);
  REQUIRE(ed.window_count() == 2);
  REQUIRE(ed.split_layout() == SplitLayout::SideBySide);
  REQUIRE(ed.is_diffing());
  REQUIRE(ed.buffer().to_string() == "a\nx\nc");  // new window shows the diffed-in file
}

TEST_CASE("diff_status_for_window reflects each side of the comparison", "[diff][windows]") {
  std::string path = "/tmp/zedit_test_diff_other2.txt";
  zedit::core::write_file(path, "a\nx\nc");

  Editor ed;
  ed.buffer() = PieceTable(std::string("a\nb\nc"));
  ed.diff_with(path);

  auto right_status = ed.diff_status_for_window(1);  // the new window (buffer_b)
  REQUIRE(right_status == std::vector<DiffLineStatus>{DiffLineStatus::Unchanged,
                                                        DiffLineStatus::Added,
                                                        DiffLineStatus::Unchanged});

  auto left_status = ed.diff_status_for_window(0);  // the original window (buffer_a)
  REQUIRE(left_status == std::vector<DiffLineStatus>{DiffLineStatus::Unchanged,
                                                       DiffLineStatus::Removed,
                                                       DiffLineStatus::Unchanged});
}

TEST_CASE("a window outside the diff pair returns an empty status", "[diff][windows]") {
  std::string path = "/tmp/zedit_test_diff_other3.txt";
  zedit::core::write_file(path, "a\nx\nc");

  Editor ed;
  ed.buffer() = PieceTable(std::string("a\nb\nc"));
  ed.diff_with(path);
  ed.split_horizontal();  // window 2: still viewing buffer_b, not a NEW buffer
  ed.open_buffer("/tmp/zedit_test_diff_unrelated.txt");  // now window 2 is unrelated

  REQUIRE(ed.diff_status_for_window(2).empty());
}

TEST_CASE(":diff opens the comparison via the key interface", "[diff][integration]") {
  std::string path = "/tmp/zedit_test_diff_ex.txt";
  zedit::core::write_file(path, "line one\nline two");

  Editor ed;
  ed.buffer() = PieceTable(std::string("line one\nchanged"));
  feed(ed, ":diff " + path + "\n");

  REQUIRE(ed.is_diffing());
  REQUIRE(ed.window_count() == 2);
  REQUIRE(ed.buffer().to_string() == "line one\nline two");
}

TEST_CASE("diff stays cached on edit (stale) and recomputes on :diffupdate or save",
          "[diff][integration]") {
  std::string path_a = "/tmp/zedit_test_diff_cache_a.txt";
  std::string path_b = "/tmp/zedit_test_diff_cache_b.txt";
  zedit::core::write_file(path_a, "hello");
  zedit::core::write_file(path_b, "hello");

  Editor ed = Editor::open_file(path_a);
  ed.diff_with(path_b);
  ed.set_current_window(0);
  REQUIRE_FALSE(ed.is_diff_stale());
  REQUIRE(ed.diff_status_for_window(0)[0] == DiffLineStatus::Unchanged);

  feed(ed, "x");  // "hello" -> "ello" in window 0's buffer
  REQUIRE(ed.is_diff_stale());
  // Still shows cached snapshot until refresh or save:
  REQUIRE(ed.diff_status_for_window(0)[0] == DiffLineStatus::Unchanged);

  // :diffupdate refreshes the diff and clears stale:
  feed(ed, ":diffupdate");
  press(ed, Key::Enter);
  REQUIRE_FALSE(ed.is_diff_stale());
  REQUIRE(ed.diff_status_for_window(0)[0] == DiffLineStatus::Removed);

  // Another edit marks stale again, and save() auto-refreshes:
  feed(ed, "u");  // undo back to "hello"
  REQUIRE(ed.is_diff_stale());
  ed.save();
  REQUIRE_FALSE(ed.is_diff_stale());
  REQUIRE(ed.diff_status_for_window(0)[0] == DiffLineStatus::Unchanged);
}

TEST_CASE("diff_with called again reuses the existing pane instead of stacking a third window",
          "[diff][windows]") {
  std::string path_b = "/tmp/zedit_test_diff_reuse_b.txt";
  std::string path_c = "/tmp/zedit_test_diff_reuse_c.txt";
  zedit::core::write_file(path_b, "a\nx\nc");
  zedit::core::write_file(path_c, "a\ny\nc");

  Editor ed;
  ed.buffer() = PieceTable(std::string("a\nb\nc"));
  ed.diff_with(path_b);
  REQUIRE(ed.window_count() == 2);

  ed.set_current_window(0);  // focus back on the original buffer
  ed.diff_with(path_c);

  REQUIRE(ed.window_count() == 2);  // still two panes, not three
  REQUIRE(ed.buffer_filename(ed.buffer_count() - 1) == path_c);

  auto right_status = ed.diff_status_for_window(1);
  REQUIRE(right_status == std::vector<DiffLineStatus>{DiffLineStatus::Unchanged,
                                                        DiffLineStatus::Added,
                                                        DiffLineStatus::Unchanged});

  // The original pane still colors correctly against the new pair --
  // this is exactly what broke before the fix, since diff_pair_ only
  // ever tracked the latest two buffers.
  auto left_status = ed.diff_status_for_window(0);
  REQUIRE(left_status == std::vector<DiffLineStatus>{DiffLineStatus::Unchanged,
                                                       DiffLineStatus::Removed,
                                                       DiffLineStatus::Unchanged});
}

TEST_CASE("synchronized scrolling keeps compare panes in lockstep and toggles cleanly",
          "[diff][scroll]") {
  std::string path_b = "/tmp/zedit_test_diff_scroll_b.txt";
  std::string a_text;
  std::string b_text;
  for (int i = 0; i < 40; ++i) {
    a_text += "line " + std::to_string(i) + "\n";
    if (i == 5) {
      b_text += "extra 1\nextra 2\nextra 3\n";
    }
    b_text += "line " + std::to_string(i) + "\n";
  }
  zedit::core::write_file(path_b, b_text);

  Editor ed;
  ed.buffer() = PieceTable(a_text);
  ed.diff_with(path_b);
  REQUIRE(ed.is_diffing());
  REQUIRE(ed.diff_sync_scroll());
  REQUIRE(ed.window_top_row(0) == 0);
  REQUIRE(ed.window_top_row(1) == 0);

  // Scroll left -> right follows
  size_t max_row = ed.window_max_top_row(0);
  ed.scroll_window_by(0, 10, max_row);
  REQUIRE(ed.window_top_row(0) == 10);
  REQUIRE(ed.window_top_row(1) == 10);

  // Scroll right -> left follows (no feedback loop)
  ed.scroll_window_by(1, -4, max_row);
  REQUIRE(ed.window_top_row(0) == 6);
  REQUIRE(ed.window_top_row(1) == 6);

  // Clamp at BOF (0) and EOF (max_row)
  ed.scroll_window_by(0, -100, max_row);
  REQUIRE(ed.window_top_row(0) == 0);
  REQUIRE(ed.window_top_row(1) == 0);
  ed.scroll_window_by(1, 500, max_row);
  REQUIRE(ed.window_top_row(0) == max_row);
  REQUIRE(ed.window_top_row(1) == max_row);

  // Toggle sync off via :diffsync -> independent scrolling
  ed.scroll_window_by(0, -static_cast<std::ptrdiff_t>(max_row), max_row);
  feed(ed, ":diffsync");
  press(ed, Key::Enter);
  REQUIRE_FALSE(ed.diff_sync_scroll());
  ed.scroll_window_by(0, 12, max_row);
  REQUIRE(ed.window_top_row(0) == 12);
  REQUIRE(ed.window_top_row(1) == 0);

  // Toggle sync back on -> no sudden jump, subsequent deltas move both cleanly
  ed.set_diff_sync_scroll(true);
  REQUIRE(ed.window_top_row(0) == 12);
  REQUIRE(ed.window_top_row(1) == 0);
  ed.scroll_window_by(0, 5, max_row);
  REQUIRE(ed.window_top_row(0) == 17);
  REQUIRE(ed.window_top_row(1) == 5);

  // Cursor-driven auto-scroll also syncs partner pane
  ed.set_window_top_row(0, 0);
  ed.set_window_top_row(1, 0);
  ed.set_current_window(0);
  ed.set_cursor(zedit::core::Cursor{25, 0});
  ed.ensure_cursor_visible(0, 10);
  REQUIRE(ed.window_top_row(0) > 0);
  REQUIRE(ed.window_top_row(1) == ed.window_top_row(0));
}

TEST_CASE("third split is not bound to diff scroll sync, and closing a diff pane exits diff",
          "[diff][scroll][windows]") {
  std::string path_b = "/tmp/zedit_test_diff_third_b.txt";
  std::string text;
  for (int i = 0; i < 30; ++i) text += "row " + std::to_string(i) + "\n";
  zedit::core::write_file(path_b, text);

  Editor ed;
  ed.buffer() = PieceTable(text);
  ed.diff_with(path_b);
  REQUIRE(ed.window_count() == 2);

  // Open a third split from window 1 -> new window is index 2
  ed.set_current_window(1);
  ed.split_vertical();
  REQUIRE(ed.window_count() == 3);
  REQUIRE(ed.is_diffing());
  REQUIRE(ed.is_diff_window(0));
  REQUIRE(ed.is_diff_window(1));
  REQUIRE_FALSE(ed.is_diff_window(2));

  ed.scroll_window_by(0, 8, ed.window_max_top_row(0));
  REQUIRE(ed.window_top_row(0) == 8);
  REQUIRE(ed.window_top_row(1) == 8);
  REQUIRE(ed.window_top_row(2) == 0);

  // Closing the non-diff pane keeps diffing intact
  ed.set_current_window(2);
  ed.close_window();
  REQUIRE(ed.window_count() == 2);
  REQUIRE(ed.is_diffing());

  // Closing one of the diff panes cleanly clears diff mode
  ed.set_current_window(1);
  ed.close_window();
  REQUIRE(ed.window_count() == 1);
  REQUIRE_FALSE(ed.is_diffing());
}

TEST_CASE("]c and [c jump between hunks with counts and stop at ends without wrapping",
          "[diff][hunks]") {
  std::string path_b = "/tmp/zedit_test_diff_hunks_b.txt";
  std::string a =
      "0\n1\n2\nOLD_A\n4\n5\n6\nOLD_B\n8\n9\n10\nOLD_C\n12";
  std::string b =
      "0\n1\n2\nNEW_A\n4\n5\n6\nNEW_B\n8\n9\n10\nNEW_C\n12";
  zedit::core::write_file(path_b, b);

  Editor ed;
  ed.buffer() = PieceTable(a);
  ed.diff_with(path_b);
  ed.set_current_window(0);
  ed.set_cursor(zedit::core::Cursor{0, 0});

  // ]c -> hunk 1 (line 3)
  feed(ed, "]c");
  REQUIRE(ed.cursor().line == 3);
  REQUIRE(ed.window_top_row(0) == ed.window_top_row(1));

  // 2]c -> hunk 3 (line 11)
  feed(ed, "2]c");
  REQUIRE(ed.cursor().line == 11);

  // ]c at last hunk -> stays put and reports "no more changes"
  feed(ed, "]c");
  REQUIRE(ed.cursor().line == 11);
  REQUIRE(ed.last_error() == "no more changes");

  // [c -> hunk 2 (line 7), clears error
  feed(ed, "[c");
  REQUIRE(ed.cursor().line == 7);
  REQUIRE(ed.last_error().empty());

  // [c -> hunk 1 (line 3)
  feed(ed, "[c");
  REQUIRE(ed.cursor().line == 3);

  // [c at first hunk -> stays put and reports "no more changes"
  feed(ed, "[c");
  REQUIRE(ed.cursor().line == 3);
  REQUIRE(ed.last_error() == "no more changes");
}

TEST_CASE("Alt+Down and Alt+Up jump hunks in gedit style while diffing, and move cursor otherwise",
          "[diff][hunks][gedit]") {
  std::string path_b = "/tmp/zedit_test_diff_gedit_b.txt";
  zedit::core::write_file(path_b, "a\nNEW1\nc\nd\nNEW2\nf");

  Editor ed;
  ed.set_editing_style(zedit::core::EditingStyle::Gedit);
  ed.buffer() = PieceTable(std::string("a\nOLD1\nc\nd\nOLD2\nf"));

  // Outside compare mode: Alt+Down acts as plain Down
  ed.set_cursor(zedit::core::Cursor{0, 0});
  press(ed, Key::AltDown);
  REQUIRE(ed.cursor().line == 1);
  press(ed, Key::AltUp);
  REQUIRE(ed.cursor().line == 0);

  // In compare mode: Alt+Down / Alt+Up jump between hunks
  ed.diff_with(path_b);
  ed.set_current_window(0);
  ed.set_cursor(zedit::core::Cursor{0, 0});

  press(ed, Key::AltDown);
  REQUIRE(ed.cursor().line == 1);
  press(ed, Key::AltDown);
  REQUIRE(ed.cursor().line == 4);
  press(ed, Key::AltDown);
  REQUIRE(ed.cursor().line == 4);
  REQUIRE(ed.last_error() == "no more changes");
  press(ed, Key::AltUp);
  REQUIRE(ed.cursor().line == 1);
}

TEST_CASE(":diffsplit, :diffoff, and :diffthis manage compare sessions cleanly", "[diff][ex]") {
  std::string path_b = "/tmp/zedit_test_diff_ex_b.txt";
  zedit::core::write_file(path_b, "one\ntwo_b\nthree");

  Editor ed;
  ed.buffer() = PieceTable(std::string("one\ntwo_a\nthree"));

  // :diffthis with only 1 window reports an error
  feed(ed, ":diffthis");
  press(ed, Key::Enter);
  REQUIRE_FALSE(ed.is_diffing());
  REQUIRE_FALSE(ed.last_error().empty());

  // :diffsplit opens compare mode
  feed(ed, ":diffsplit " + path_b);
  press(ed, Key::Enter);
  REQUIRE(ed.is_diffing());
  REQUIRE(ed.window_count() == 2);

  // :diffoff leaves compare mode without closing either pane
  feed(ed, ":diffoff");
  press(ed, Key::Enter);
  REQUIRE_FALSE(ed.is_diffing());
  REQUIRE(ed.window_count() == 2);

  // :diffthis re-pairs the two open panes
  feed(ed, ":diffthis");
  press(ed, Key::Enter);
  REQUIRE(ed.is_diffing());
  REQUIRE(ed.diff_status_for_window(0)[1] == DiffLineStatus::Removed);
  REQUIRE(ed.diff_status_for_window(1)[1] == DiffLineStatus::Added);
}

TEST_CASE("diff refuses binary files without opening a broken split", "[diff][binary]") {
  std::string bin_path = "/tmp/zedit_test_diff_binary.bin";
  std::string bin_data = "ELF";
  bin_data.push_back('\0');
  bin_data += "binary";
  zedit::core::write_file(bin_path, bin_data);

  Editor ed;
  ed.buffer() = PieceTable(std::string("plain text\n"));
  ed.diff_with(bin_path);
  REQUIRE_FALSE(ed.is_diffing());
  REQUIRE(ed.window_count() == 1);
  REQUIRE(ed.last_error().find("binary") != std::string::npos);
}

TEST_CASE("diff timeout keeps both panes open and skips highlighting", "[diff][timeout]") {
  std::string path_b = "/tmp/zedit_test_diff_timeout_b.txt";
  std::string a_text, b_text;
  for (int i = 0; i < 200; ++i) {
    a_text += "left_" + std::to_string(i) + "\n";
    b_text += "right_" + std::to_string(i) + "\n";
  }
  zedit::core::write_file(path_b, b_text);

  Editor ed;
  ed.buffer() = PieceTable(a_text);
  zedit::core::DiffOptions opts;
  opts.max_steps = 5;
  ed.diff_with(path_b, opts);
  REQUIRE(ed.is_diffing());
  REQUIRE(ed.window_count() == 2);
  REQUIRE(ed.is_diff_timed_out());
  REQUIRE(ed.aligned_diff() == nullptr);
  REQUIRE(ed.diff_status_for_window(0).empty());
  REQUIRE(ed.last_error().find("timed out") != std::string::npos);
}

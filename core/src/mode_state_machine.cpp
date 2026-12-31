#include "zedit/core/mode_state_machine.hpp"

#include "zedit/core/utf8.hpp"

#include <algorithm>
#include <utility>

#include "zedit/core/command_line.hpp"
#include "zedit/core/config.hpp"
#include "zedit/core/editor.hpp"
#include "zedit/core/file_io.hpp"
#include "zedit/core/motion.hpp"
#include "zedit/core/operator.hpp"
#include "zedit/core/search.hpp"

namespace zedit::core {

namespace {

std::string unsaved_buffer_error(const Editor& ed, size_t index, const char* code = "E162") {
  const std::string& name = ed.buffer_filename(index);
  return std::string(code) + ": No write since last change for buffer \"" +
         (name.empty() ? std::string("[No Name]") : name) + "\" (add ! to override)";
}

}  // namespace

namespace {

size_t offset_left_within_line(Editor& ed, size_t offset) {
  size_t line = ed.offset_to_cursor(offset).line;
  size_t line_start = ed.buffer().line_start_offset(line);
  if (offset <= line_start) return line_start;
  return line_start + utf8_prev(ed.buffer().line_text(line), offset - line_start);
}

size_t offset_right_within_line(Editor& ed, size_t offset) {
  Cursor c = ed.offset_to_cursor(offset);
  size_t line_start = ed.buffer().line_start_offset(c.line);
  std::string text = ed.buffer().line_text(c.line);
  size_t max_offset = line_start + text.size();
  return offset < max_offset ? line_start + utf8_next(text, offset - line_start) : max_offset;
}

}  // namespace

KeyResult ModeStateMachine::handle_key(KeyEvent ev, Editor& ed) {
  if (ev.key == Key::CtrlA && mode_ != Mode::CommandLine && mode_ != Mode::Search) {
    select_all(ed);
    return KeyResult{};
  }
  if (ev.key == Key::CtrlS) {
    // Global save shortcut -- works from any mode (including mid-typing
    // in Insert, like every other GUI editor's Ctrl-S) without leaving it.
    last_error_.clear();  // don't leave an earlier failure up after a good save
    try {
      ed.save();
    } catch (const FileIoError& e) {
      last_error_ = e.what();
    }
    return KeyResult{};
  }
  if (style_ == EditingStyle::Gedit) {
    return handle_gedit_key(ev, ed);
  }
  switch (mode_) {
    case Mode::Normal:
      return handle_normal(ev, ed);
    case Mode::Insert:
      return handle_insert(ev, ed);
    case Mode::CommandLine:
      return handle_command_line(ev, ed);
    case Mode::Visual:
    case Mode::VisualLine:
      return handle_visual(ev, ed);
    case Mode::Search:
      return handle_search(ev, ed);
  }
  return KeyResult{};
}

void ModeStateMachine::reset_pending() { pending_ = PendingCommand{}; }

bool ModeStateMachine::apply_plain_motion(char ch, Editor& ed, int repeat) {
  repeat = std::max(repeat, 1);
  switch (ch) {
    case 'h':
      for (int i = 0; i < repeat; ++i) ed.move_left();
      return true;
    case 'l':
      for (int i = 0; i < repeat; ++i) ed.move_right();
      return true;
    case 'k':
      for (int i = 0; i < repeat; ++i) ed.move_up();
      return true;
    case 'j':
      for (int i = 0; i < repeat; ++i) ed.move_down();
      return true;
    case 'w': {
      size_t offset = ed.cursor_offset();
      for (int i = 0; i < repeat; ++i) offset = motion_word_forward(ed.buffer(), offset);
      ed.set_cursor(ed.offset_to_cursor(offset));
      ed.clamp_cursor_to_line();
      return true;
    }
    case 'b': {
      size_t offset = ed.cursor_offset();
      for (int i = 0; i < repeat; ++i) offset = motion_word_backward(ed.buffer(), offset);
      ed.set_cursor(ed.offset_to_cursor(offset));
      return true;
    }
    case 'e': {
      size_t offset = ed.cursor_offset();
      for (int i = 0; i < repeat; ++i) offset = motion_word_end_forward(ed.buffer(), offset);
      ed.set_cursor(ed.offset_to_cursor(offset));
      return true;
    }
    case '0': {
      size_t offset = motion_line_start(ed.buffer(), ed.cursor_offset());
      ed.set_cursor(ed.offset_to_cursor(offset));
      return true;
    }
    case '$': {
      size_t offset = motion_line_end(ed.buffer(), ed.cursor_offset());
      ed.set_cursor(ed.offset_to_cursor(offset));
      return true;
    }
    case '%': {
      // Unlike the other motions here, a count before "%" means something
      // different in real vim (jump to that percentage of the file) --
      // deliberately not implemented, so a count is just ignored rather
      // than misinterpreted.
      auto target = motion_matching_bracket(ed.buffer(), ed.cursor_offset());
      if (target) {
        ed.set_cursor(ed.offset_to_cursor(*target));
      }
      return true;
    }
    default:
      return false;
  }
}

bool ModeStateMachine::resolve_charwise_motion(char ch, OperatorKind op, int count,
                                                Editor& ed, size_t& b, bool& inclusive) {
  switch (ch) {
    case 'w':
      // Real vim's "cw" acts like "ce" (stops at the end of the word rather
      // than eating the trailing whitespace that plain "w" would consume) --
      // otherwise "cwfoo" on "bar baz" would leave a stray leading space.
      if (op == OperatorKind::Change) {
        for (int i = 0; i < count; ++i) b = motion_word_end_forward(ed.buffer(), b);
        inclusive = true;
      } else {
        for (int i = 0; i < count; ++i) b = motion_word_forward(ed.buffer(), b);
      }
      return true;
    case 'b':
      for (int i = 0; i < count; ++i) b = motion_word_backward(ed.buffer(), b);
      return true;
    case 'e':
      for (int i = 0; i < count; ++i) b = motion_word_end_forward(ed.buffer(), b);
      inclusive = true;
      return true;
    case '0':
      b = motion_line_start(ed.buffer(), b);
      return true;
    case '$':
      b = motion_line_end(ed.buffer(), b);
      inclusive = true;
      return true;
    case 'h':
      for (int i = 0; i < count; ++i) b = offset_left_within_line(ed, b);
      return true;
    case 'l':
      for (int i = 0; i < count; ++i) b = offset_right_within_line(ed, b);
      return true;
    case '%': {
      auto target = motion_matching_bracket(ed.buffer(), b);
      if (!target) {
        return false;  // no bracket on this line / unbalanced -- cancel the operator
      }
      b = *target;
      inclusive = true;
      return true;
    }
    default:
      return false;
  }
}

void ModeStateMachine::finish_pending_operator(char ch, Editor& ed) {
  OperatorKind op = *pending_.op;
  int count = pending_.count > 0 ? pending_.count : 1;
  char register_name = pending_.register_name;

  if (pending_.awaiting_inner_object) {
    if (ch == 'w') {
      Range r = text_object_inner_word(ed.buffer(), ed.cursor_offset());
      execute_operator_charwise(op, r, ed, register_name);
      if (op == OperatorKind::Delete) {
        ed.clamp_cursor_to_line();
        last_change_ = LastChange{ChangeKind::TextObjectOperator, op, 0, 0, 1, false, register_name, {}};
      } else if (op == OperatorKind::Change) {
        mode_ = Mode::Insert;
        begin_insert_change(LastChange{ChangeKind::TextObjectOperator, op, 0, 0, 1, false, register_name, {}});
      }
    }
    reset_pending();
    return;
  }

  if (ch == 'i') {
    pending_.awaiting_inner_object = true;
    return;
  }

  bool doubled = (op == OperatorKind::Delete && ch == 'd') ||
                 (op == OperatorKind::Yank && ch == 'y') ||
                 (op == OperatorKind::Change && ch == 'c');
  if (doubled) {
    execute_operator_linewise(op, ed.cursor().line, count, ed, register_name);
    if (op == OperatorKind::Change) {
      mode_ = Mode::Insert;
      begin_insert_change(LastChange{ChangeKind::LinewiseOperator, op, 0, 0, count, false, register_name, {}});
    } else if (op == OperatorKind::Delete) {
      last_change_ = LastChange{ChangeKind::LinewiseOperator, op, 0, 0, count, false, register_name, {}};
    }
    reset_pending();
    return;
  }

  size_t a = ed.cursor_offset();
  size_t b = a;
  bool inclusive = false;
  bool valid_motion = resolve_charwise_motion(ch, op, count, ed, b, inclusive);

  if (valid_motion) {
    size_t lo = std::min(a, b);
    size_t hi = std::max(a, b);
    if (inclusive) hi = std::min(hi + 1, ed.buffer().size());
    execute_operator_charwise(op, Range{lo, hi}, ed, register_name);
    if (op == OperatorKind::Delete) {
      ed.clamp_cursor_to_line();
      last_change_ = LastChange{ChangeKind::CharwiseOperator, op, ch, 0, count, false, register_name, {}};
    } else if (op == OperatorKind::Change) {
      mode_ = Mode::Insert;
      begin_insert_change(LastChange{ChangeKind::CharwiseOperator, op, ch, 0, count, false, register_name, {}});
    }
  }
  reset_pending();
}

void ModeStateMachine::select_all(Editor& ed) {
  reset_pending();
  mode_ = Mode::VisualLine;
  visual_anchor_ = Cursor{0, 0};
  size_t total_lines = ed.buffer().line_count();
  size_t last_line = total_lines > 0 ? total_lines - 1 : 0;
  ed.set_cursor(Cursor{last_line, 0});
}

void ModeStateMachine::select_word_at_cursor(Editor& ed) {
  reset_pending();
  Range r = text_object_inner_word(ed.buffer(), ed.cursor_offset());
  if (r.end <= r.start) {
    return;  // empty buffer -- nothing to select
  }
  visual_anchor_ = ed.offset_to_cursor(r.start);
  mode_ = Mode::Visual;
  ed.set_cursor(ed.offset_to_cursor(r.end - 1));  // Visual's cursor is inclusive of the last char
}

void ModeStateMachine::start_visual_selection(Editor& ed) {
  reset_pending();
  enter_visual(Mode::Visual, ed);
}

void ModeStateMachine::enter_visual(Mode which, Editor& ed) {
  visual_anchor_ = ed.cursor();
  mode_ = which;
}

void ModeStateMachine::set_editing_style(EditingStyle style) {
  style_ = style;
  reset_pending();
  command_line_buffer_.clear();
  // Whatever vim mode was active (Normal, CommandLine, Search, or a
  // Visual selection) stops being reachable the moment gedit style takes
  // over, so land in Insert -- the one mode gedit style actually knows
  // how to be in -- same as Escape would from any of those. A Visual
  // selection specifically is left alone rather than collapsed: it's
  // still a perfectly good selection under gedit-style rules (Shift+
  // Arrow/double-click produce the exact same Visual-mode state), so
  // there's no reason to discard it just because the style changed.
  if (mode_ != Mode::Visual && mode_ != Mode::VisualLine) {
    mode_ = Mode::Insert;
  }
}

// No Normal-mode command grammar at all: every key either manages a
// Shift+Arrow/double-click/Ctrl-A selection (Visual/VisualLine, exactly
// the same representation vim style already uses -- draw_selection() and
// friends need no gedit-specific rendering path) or is handled by
// reusing handle_insert() outright, since "always behave like a plain
// text box" is precisely what Insert mode already does. The only new
// logic here is: Shift+Arrow starts/extends a selection, typing over an
// active selection replaces it (vim's own Visual "c" already means
// exactly that -- delete then enter Insert), and Ctrl-C/Ctrl-X need
// their own handling since handle_insert doesn't implement them (vim
// style never needed to; Normal/Visual mode's own handlers already
// cover copy/cut there).
KeyResult ModeStateMachine::handle_gedit_key(KeyEvent ev, Editor& ed) {
  bool has_selection = (mode_ == Mode::Visual || mode_ == Mode::VisualLine);

  // Alt+Down / Alt+Up (Option+Down / Option+Up on macOS): jump between
  // diff hunks when compare mode is active. Outside compare mode, preserve
  // today's behavior (acts as plain Up/Down).
  if (ev.key == Key::AltDown) {
    if (ed.is_diffing()) {
      mode_ = Mode::Insert;
      ed.next_diff_hunk(1);
      return KeyResult{};
    }
    ev.key = Key::Down;
  } else if (ev.key == Key::AltUp) {
    if (ed.is_diffing()) {
      mode_ = Mode::Insert;
      ed.prev_diff_hunk(1);
      return KeyResult{};
    }
    ev.key = Key::Up;
  }

  if (ev.key == Key::ShiftLeft || ev.key == Key::ShiftRight || ev.key == Key::ShiftUp ||
      ev.key == Key::ShiftDown) {
    if (!has_selection) {
      visual_anchor_ = ed.cursor();
      mode_ = Mode::Visual;
    }
    switch (ev.key) {
      case Key::ShiftLeft:
        ed.move_left();
        break;
      case Key::ShiftRight:
        ed.move_right();
        break;
      case Key::ShiftUp:
        ed.move_up();
        break;
      case Key::ShiftDown:
        ed.move_down();
        break;
      default:
        break;
    }
    return KeyResult{};
  }

  if (ev.key == Key::Escape) {
    mode_ = Mode::Insert;  // collapses any active selection; a no-op otherwise
    return KeyResult{};
  }

  if (ev.key == Key::CtrlC) {
    if (has_selection) {
      finish_operator_on_visual_selection(OperatorKind::Yank, ed);
      mode_ = Mode::Insert;  // Yank leaves mode_ == Normal; gedit style has no such mode
    } else {
      // No selection to copy -- yank the current line, same fallback
      // vim style's own standalone Ctrl-C already uses.
      execute_operator_linewise(OperatorKind::Yank, ed.cursor().line, 1, ed,
                                 pending_.register_name);
    }
    return KeyResult{};
  }
  if (ev.key == Key::CtrlX) {
    if (has_selection) {
      finish_operator_on_visual_selection(OperatorKind::Delete, ed);
    } else {
      execute_operator_linewise(OperatorKind::Delete, ed.cursor().line, 1, ed,
                                 pending_.register_name);
    }
    mode_ = Mode::Insert;
    return KeyResult{};
  }

  if (has_selection) {
    bool replaces_selection =
        (ev.key == Key::Char || ev.key == Key::Enter || ev.key == Key::Tab ||
         ev.key == Key::CtrlP);
    if (ev.key == Key::Backspace || replaces_selection) {
      // Deliberately OperatorKind::Delete, not vim's own Visual "c" --
      // Change's *linewise* path leaves a placeholder blank line behind
      // (correct for vim's own "cc"/VC, which must still land you on
      // some line to keep editing), which would turn a gedit-style
      // "select all, type X" into "\nX" instead of "X". Delete has no
      // such placeholder for either linewise or charwise selections, so
      // it's the clean "remove exactly this, nothing more" this needs.
      // The register (and so the system clipboard) is left untouched, as
      // in any GUI editor: replacing a selection isn't copying it, and
      // Ctrl-P over a selection must paste what was copied, not the text
      // it's replacing.
      ed.preserving_unnamed_register(
          [&] { finish_operator_on_visual_selection(OperatorKind::Delete, ed); });
      mode_ = Mode::Insert;
      if (ev.key == Key::Backspace) {
        return KeyResult{};  // Backspace alone just removes the selection, nothing more
      }
      // replaces_selection: fall through to handle_insert below to
      // perform the actual insertion at the now-collapsed cursor.
    } else {
      // Arrows and anything else not otherwise handled: collapse the
      // selection without touching its text, then fall through so (for
      // arrows) the actual movement still happens -- matching how any
      // GUI editor's arrow keys both deselect and move.
      mode_ = Mode::Insert;
    }
  }

  return handle_insert(ev, ed);
}

void ModeStateMachine::finish_operator_on_visual_selection(OperatorKind op, Editor& ed) {
  bool linewise = (mode_ == Mode::VisualLine);
  Cursor a = visual_anchor_;
  Cursor b = ed.cursor();
  mode_ = Mode::Normal;

  if (linewise) {
    size_t start_line = std::min(a.line, b.line);
    size_t end_line = std::max(a.line, b.line);
    int count = static_cast<int>(end_line - start_line + 1);
    execute_operator_linewise(op, start_line, count, ed);
  } else {
    size_t offset_a = ed.buffer().line_col_to_offset(a.line, a.col);
    size_t offset_b = ed.buffer().line_col_to_offset(b.line, b.col);
    size_t lo = std::min(offset_a, offset_b);
    // The selection is inclusive of the character under its far end: take
    // that whole code point, not just its first byte. Past the end of the
    // line (the newline itself) it is one byte, as before.
    const Cursor& end_c = offset_a >= offset_b ? a : b;
    const std::string end_line = ed.buffer().line_text(end_c.line);
    size_t end_len = utf8_char_end(end_line, end_c.col) - end_c.col;
    size_t hi = std::min(std::max(offset_a, offset_b) + end_len, ed.buffer().size());
    execute_operator_charwise(op, Range{lo, hi}, ed);
  }

  if (op == OperatorKind::Delete) ed.clamp_cursor_to_line();
  if (op == OperatorKind::Change) mode_ = Mode::Insert;
  reset_pending();
}

void ModeStateMachine::begin_insert_change(LastChange lc) {
  pending_change_ = std::move(lc);
  insert_session_text_.clear();
}

void ModeStateMachine::replay_insert_text(const std::string& text, Editor& ed) {
  ed.insert_text_at_cursor(text);
  ed.clamp_cursor_to_line();
}

void ModeStateMachine::repeat_last_change(Editor& ed) {
  const LastChange& lc = last_change_;
  switch (lc.kind) {
    case ChangeKind::None:
      return;
    case ChangeKind::DeleteChar:
      execute_delete_char(lc.count, ed, lc.register_name);
      return;
    case ChangeKind::Paste:
      execute_paste(lc.paste_before, lc.count, ed, lc.register_name);
      return;
    case ChangeKind::LinewiseOperator:
      execute_operator_linewise(lc.op, ed.cursor().line, lc.count, ed, lc.register_name);
      if (lc.op == OperatorKind::Delete) {
        ed.clamp_cursor_to_line();
      } else {
        replay_insert_text(lc.typed_text, ed);
      }
      return;
    case ChangeKind::CharwiseOperator: {
      size_t a = ed.cursor_offset();
      size_t b = a;
      bool inclusive = false;
      if (!resolve_charwise_motion(lc.motion_ch, lc.op, lc.count, ed, b, inclusive)) {
        return;
      }
      size_t lo = std::min(a, b);
      size_t hi = std::max(a, b);
      if (inclusive) hi = std::min(hi + 1, ed.buffer().size());
      execute_operator_charwise(lc.op, Range{lo, hi}, ed, lc.register_name);
      if (lc.op == OperatorKind::Delete) {
        ed.clamp_cursor_to_line();
      } else {
        replay_insert_text(lc.typed_text, ed);
      }
      return;
    }
    case ChangeKind::TextObjectOperator: {
      Range r = text_object_inner_word(ed.buffer(), ed.cursor_offset());
      execute_operator_charwise(lc.op, r, ed, lc.register_name);
      if (lc.op == OperatorKind::Delete) {
        ed.clamp_cursor_to_line();
      } else {
        replay_insert_text(lc.typed_text, ed);
      }
      return;
    }
    case ChangeKind::PlainInsert:
      ed.begin_undo_group();
      switch (lc.insert_trigger) {
        case 'a': {
          Cursor c = ed.cursor();
          size_t len = ed.buffer().line_text(c.line).size();
          if (c.col < len) {
            ++c.col;
            ed.set_cursor(c);
          }
          break;
        }
        case 'o':
          ed.open_line_below();
          break;
        case 'O':
          ed.open_line_above();
          break;
        default:
          break;  // 'i': insert right where the cursor already is
      }
      replay_insert_text(lc.typed_text, ed);
      return;
  }
}

KeyResult ModeStateMachine::handle_normal(KeyEvent ev, Editor& ed) {
  if (ev.key == Key::Escape) {
    reset_pending();
    return KeyResult{};
  }
  if (ev.key == Key::CtrlR) {
    ed.redo();
    reset_pending();
    return KeyResult{};
  }
  if (ev.key == Key::CtrlW) {
    ed.next_window();
    reset_pending();
    return KeyResult{};
  }
  if (ev.key == Key::CtrlP) {
    execute_paste(/*before=*/false, 1, ed, pending_.register_name);
    last_change_ = LastChange{ChangeKind::Paste, OperatorKind::Delete, 0, 0, 1, false,
                               pending_.register_name, {}};
    reset_pending();
    return KeyResult{};
  }
  if (ev.key == Key::CtrlC) {
    // Standalone Ctrl-C (no active Visual selection) copies the current
    // line, matching vim's "yy" -- the closest thing to "copy" you can do
    // without a selection.
    execute_operator_linewise(OperatorKind::Yank, ed.cursor().line, 1, ed,
                               pending_.register_name);
    reset_pending();
    return KeyResult{};
  }
  if (ev.key == Key::CtrlX) {
    // Standalone Ctrl-X (no active Visual selection) cuts the current
    // line, matching vim's "dd" -- delete already yanks into the
    // register, so this is "copy the line, then remove it" in one step,
    // same relationship CtrlC/CtrlX have in any GUI editor.
    execute_operator_linewise(OperatorKind::Delete, ed.cursor().line, 1, ed,
                               pending_.register_name);
    reset_pending();
    return KeyResult{};
  }

  int repeat = pending_.count > 0 ? pending_.count : 1;

  if (ev.key == Key::Left) {
    apply_plain_motion('h', ed, repeat);
    reset_pending();
    return KeyResult{};
  }
  if (ev.key == Key::Right) {
    apply_plain_motion('l', ed, repeat);
    reset_pending();
    return KeyResult{};
  }
  if (ev.key == Key::Up || ev.key == Key::AltUp) {
    apply_plain_motion('k', ed, repeat);
    reset_pending();
    return KeyResult{};
  }
  if (ev.key == Key::Down || ev.key == Key::AltDown) {
    apply_plain_motion('j', ed, repeat);
    reset_pending();
    return KeyResult{};
  }
  if (ev.key != Key::Char) {
    return KeyResult{};
  }

  char ch = ev.ch;

  if (pending_.awaiting_register_name) {
    pending_.awaiting_register_name = false;
    if (ch >= 'a' && ch <= 'z') {
      pending_.register_name = ch;
      return KeyResult{};
    }
    reset_pending();
    return KeyResult{};
  }

  if (pending_.awaiting_bracket_next) {
    pending_.awaiting_bracket_next = false;
    if (ch == 'c') {
      ed.next_diff_hunk(repeat);
    }
    reset_pending();
    return KeyResult{};
  }
  if (pending_.awaiting_bracket_prev) {
    pending_.awaiting_bracket_prev = false;
    if (ch == 'c') {
      ed.prev_diff_hunk(repeat);
    }
    reset_pending();
    return KeyResult{};
  }

  if (pending_.awaiting_g_command) {
    pending_.awaiting_g_command = false;
    if (ch == 'd') {
      ed.go_to_definition();
    } else if (ch == 'g') {
      // "gg" / "[count]gg" -- go to the first line, or line [count].
      size_t total = ed.buffer().line_count();
      size_t target = pending_.count > 0
                           ? std::min(static_cast<size_t>(pending_.count) - 1,
                                      total > 0 ? total - 1 : 0)
                           : 0;
      ed.set_cursor(Cursor{target, 0});
      ed.clamp_cursor_to_line();
    }
    reset_pending();
    return KeyResult{};
  }

  if (pending_.op.has_value()) {
    finish_pending_operator(ch, ed);
    return KeyResult{};
  }

  if ((ch >= '1' && ch <= '9') || (ch == '0' && pending_.count > 0)) {
    pending_.count = pending_.count * 10 + (ch - '0');
    return KeyResult{};
  }

  if (!replaying_remap_ && pending_.count == 0) {
    auto it = normal_remap_.find(ch);
    if (it != normal_remap_.end()) {
      std::string rhs = it->second;
      reset_pending();
      replaying_remap_ = true;
      for (char rc : rhs) {
        handle_key(KeyEvent{Key::Char, rc}, ed);
      }
      replaying_remap_ = false;
      return KeyResult{};
    }
  }

  if (apply_plain_motion(ch, ed, repeat)) {
    reset_pending();
    return KeyResult{};
  }

  switch (ch) {
    case 'i':
      ed.begin_undo_group();
      mode_ = Mode::Insert;
      begin_insert_change(LastChange{ChangeKind::PlainInsert, OperatorKind::Delete, 0, 'i', 1, false, 0, {}});
      break;
    case 'a': {
      ed.begin_undo_group();
      Cursor c = ed.cursor();
      const std::string line = ed.buffer().line_text(c.line);
      if (c.col < line.size()) {
        c.col = utf8_next(line, c.col);  // past the whole code point
        ed.set_cursor(c);
      }
      mode_ = Mode::Insert;
      begin_insert_change(LastChange{ChangeKind::PlainInsert, OperatorKind::Delete, 0, 'a', 1, false, 0, {}});
      break;
    }
    case 'o':
      ed.begin_undo_group();
      ed.open_line_below();
      mode_ = Mode::Insert;
      begin_insert_change(LastChange{ChangeKind::PlainInsert, OperatorKind::Delete, 0, 'o', 1, false, 0, {}});
      break;
    case 'O':
      ed.begin_undo_group();
      ed.open_line_above();
      mode_ = Mode::Insert;
      begin_insert_change(LastChange{ChangeKind::PlainInsert, OperatorKind::Delete, 0, 'O', 1, false, 0, {}});
      break;
    case ':':
      mode_ = Mode::CommandLine;
      command_line_buffer_.clear();
      line_input_prefix_ = ':';
      break;
    case '/':
    case '?':
      mode_ = Mode::Search;
      command_line_buffer_.clear();
      line_input_prefix_ = ch;
      break;
    case 'n':
      ed.jump_to_search(ed.last_search_forward());
      break;
    case 'N':
      ed.jump_to_search(!ed.last_search_forward());
      break;
    case '*':
    case '#': {
      Range word = text_object_inner_word(ed.buffer(), ed.cursor_offset());
      if (word.end > word.start) {
        std::string pattern = ed.buffer().text_range(word.start, word.end - word.start);
        ed.set_last_search(pattern, ch == '*');
        ed.jump_to_search(ch == '*');
      }
      break;
    }
    case '"':
      pending_.awaiting_register_name = true;
      return KeyResult{};
    case 'g':
      pending_.awaiting_g_command = true;
      return KeyResult{};
    case ']':
      pending_.awaiting_bracket_next = true;
      return KeyResult{};
    case '[':
      pending_.awaiting_bracket_prev = true;
      return KeyResult{};
    case 'K':
      ed.request_hover();
      break;
    case 'd':
      pending_.op = OperatorKind::Delete;
      return KeyResult{};
    case 'y':
      pending_.op = OperatorKind::Yank;
      return KeyResult{};
    case 'c':
      pending_.op = OperatorKind::Change;
      return KeyResult{};
    case 'x':
      execute_delete_char(repeat, ed, pending_.register_name);
      last_change_ = LastChange{ChangeKind::DeleteChar, OperatorKind::Delete, 0, 0, repeat, false,
                                 pending_.register_name, {}};
      break;
    case 'p':
      execute_paste(/*before=*/false, repeat, ed, pending_.register_name);
      last_change_ = LastChange{ChangeKind::Paste, OperatorKind::Delete, 0, 0, repeat, false,
                                 pending_.register_name, {}};
      break;
    case 'P':
      execute_paste(/*before=*/true, repeat, ed, pending_.register_name);
      last_change_ = LastChange{ChangeKind::Paste, OperatorKind::Delete, 0, 0, repeat, true,
                                 pending_.register_name, {}};
      break;
    case '.':
      repeat_last_change(ed);
      break;
    case 'u':
      ed.undo();
      break;
    case 'v':
      enter_visual(Mode::Visual, ed);
      break;
    case 'V':
      enter_visual(Mode::VisualLine, ed);
      break;
    case 'G': {
      // "G" / "[count]G" -- go to the last line, or line [count].
      size_t total = ed.buffer().line_count();
      size_t target = pending_.count > 0
                          ? std::min(static_cast<size_t>(pending_.count) - 1,
                                     total > 0 ? total - 1 : 0)
                          : (total > 0 ? total - 1 : 0);
      ed.set_cursor(Cursor{target, 0});
      ed.clamp_cursor_to_line();
      break;
    }
    default:
      break;
  }
  reset_pending();
  return KeyResult{};
}

KeyResult ModeStateMachine::handle_insert(KeyEvent ev, Editor& ed) {
  if (ev.key == Key::Escape) {
    mode_ = Mode::Normal;
    ed.clamp_cursor_to_line();
    if (pending_change_.has_value()) {
      pending_change_->typed_text = insert_session_text_;
      last_change_ = std::move(*pending_change_);
      pending_change_.reset();
    }
  } else if (ev.key == Key::Enter) {
    // Auto-indent: the new line inherits the leading whitespace of the
    // line the cursor was on, computed *before* the newline splits it.
    std::string indent = ed.leading_whitespace_of_line(ed.cursor().line);
    ed.insert_char('\n');
    insert_session_text_.push_back('\n');
    for (char c : indent) {
      ed.insert_char(c);
      insert_session_text_.push_back(c);
    }
  } else if (ev.key == Key::Backspace) {
    ed.backspace();
    if (!insert_session_text_.empty()) {
      // Backspace removed a whole code point, so drop one here too, not just
      // its last byte, or '.' would replay a stray lead byte.
      insert_session_text_.erase(utf8_prev(insert_session_text_, insert_session_text_.size()));
    }
  } else if (ev.key == Key::Left) {
    ed.move_left();
  } else if (ev.key == Key::Right) {
    ed.move_right();
  } else if (ev.key == Key::Up || ev.key == Key::AltUp) {
    ed.move_up();
  } else if (ev.key == Key::Down || ev.key == Key::AltDown) {
    ed.move_down();
  } else if (ev.key == Key::Char) {
    ed.insert_char(ev.ch);
    insert_session_text_.push_back(ev.ch);
  } else if (ev.key == Key::Tab) {
    for (int i = 0; i < ed.tabstop(); ++i) {
      ed.insert_char(' ');
      insert_session_text_.push_back(' ');
    }
  } else if (ev.key == Key::CtrlP) {
    // Unlike Normal-mode Ctrl-P (which is vim's 'p': linewise paste lands
    // on its own line below), this splices the register's raw text in at
    // the cursor, matching how paste behaves inside a text field in any
    // GUI editor -- you're mid-sentence, not placing a whole line.
    ed.sync_unnamed_from_clipboard();
    // One edit for the whole paste: per-byte inserts re-copied the buffer,
    // re-parsed it and re-sent it to clangd for every byte (quadratic).
    const std::string text = ed.unnamed_register().text;
    ed.insert_text_at_cursor(text);
    insert_session_text_ += text;
  }
  return KeyResult{};
}

KeyResult ModeStateMachine::handle_visual(KeyEvent ev, Editor& ed) {
  if (ev.key == Key::Escape) {
    mode_ = Mode::Normal;
    reset_pending();
    return KeyResult{};
  }
  if (ev.key == Key::Left) {
    apply_plain_motion('h', ed, 1);
    return KeyResult{};
  }
  if (ev.key == Key::Right) {
    apply_plain_motion('l', ed, 1);
    return KeyResult{};
  }
  if (ev.key == Key::Up || ev.key == Key::AltUp) {
    apply_plain_motion('k', ed, 1);
    return KeyResult{};
  }
  if (ev.key == Key::Down || ev.key == Key::AltDown) {
    apply_plain_motion('j', ed, 1);
    return KeyResult{};
  }
  if (ev.key == Key::CtrlC) {
    // Copy the selection and return to Normal mode, matching vim's own
    // 'y' in Visual mode (yank always exits Visual) and a GUI editor's
    // Ctrl-C (copy never destroys the selection's source text).
    finish_operator_on_visual_selection(OperatorKind::Yank, ed);
    return KeyResult{};
  }
  if (ev.key == Key::CtrlX) {
    // Cut the selection -- same as pressing 'd' in Visual mode (delete
    // yanks into the register first), just reachable via the GUI-editor
    // shortcut too.
    finish_operator_on_visual_selection(OperatorKind::Delete, ed);
    return KeyResult{};
  }
  if (ev.key != Key::Char) {
    return KeyResult{};
  }

  switch (ev.ch) {
    case 'h':
    case 'l':
    case 'j':
    case 'k':
    case 'w':
    case 'b':
    case 'e':
    case '0':
    case '$':
      apply_plain_motion(ev.ch, ed, 1);
      break;
    case 'd':
      finish_operator_on_visual_selection(OperatorKind::Delete, ed);
      break;
    case 'y':
      finish_operator_on_visual_selection(OperatorKind::Yank, ed);
      break;
    case 'c':
      finish_operator_on_visual_selection(OperatorKind::Change, ed);
      break;
    default:
      break;
  }
  return KeyResult{};
}

KeyResult ModeStateMachine::handle_command_line(KeyEvent ev, Editor& ed) {
  if (ev.key == Key::Escape) {
    command_line_buffer_.clear();
    mode_ = Mode::Normal;
    return KeyResult{};
  }
  if (ev.key == Key::Backspace) {
    if (command_line_buffer_.empty()) {
      mode_ = Mode::Normal;
    } else {
      command_line_buffer_.pop_back();
    }
    return KeyResult{};
  }
  if (ev.key == Key::Char) {
    command_line_buffer_.push_back(ev.ch);
    return KeyResult{};
  }
  if (ev.key != Key::Enter) {
    return KeyResult{};
  }

  ExCommand cmd = parse_ex_command(command_line_buffer_);
  command_line_buffer_.clear();
  mode_ = Mode::Normal;
  last_error_.clear();

  switch (cmd.kind) {
    case ExCommandKind::Write:
    case ExCommandKind::ForceWrite:
      try {
        ed.save(/*force=*/cmd.kind == ExCommandKind::ForceWrite);
      } catch (const FileIoError& e) {
        last_error_ = e.what();
      }
      break;
    case ExCommandKind::Quit:
      // Like vim: refuse while ANY buffer has unsaved changes, not just
      // the current one (":q!" discards them all).
      if (auto dirty = ed.first_dirty_buffer()) {
        last_error_ = unsaved_buffer_error(ed, *dirty);
      } else {
        ed.request_quit();
      }
      break;
    case ExCommandKind::ForceQuit:
      ed.discard_all_and_quit();
      break;
    case ExCommandKind::WriteQuit:
    case ExCommandKind::ForceWriteQuit:
      try {
        ed.save(/*force=*/cmd.kind == ExCommandKind::ForceWriteQuit);
        // Saving this buffer says nothing about the others.
        if (auto dirty = ed.first_dirty_buffer()) {
          last_error_ = unsaved_buffer_error(ed, *dirty);
        } else {
          ed.request_quit();
        }
      } catch (const FileIoError& e) {
        last_error_ = e.what();
      }
      break;
    case ExCommandKind::Edit:
      if (cmd.argument.empty()) {
        last_error_ = "no file name";
      } else {
        try {
          ed.open_buffer(cmd.argument);
        } catch (const FileIoError& e) {
          last_error_ = e.what();
        }
      }
      break;
    case ExCommandKind::NextBuffer:
      ed.next_buffer();
      break;
    case ExCommandKind::PrevBuffer:
      ed.prev_buffer();
      break;
    case ExCommandKind::ListBuffers:
      // The buffer list itself is rendered by the frontend (tab bar); this
      // command has nothing further to do at the core layer.
      break;
    case ExCommandKind::CloseBuffer:
      if (ed.dirty()) {
        last_error_ = unsaved_buffer_error(ed, ed.current_buffer_index(), "E89");
      } else {
        ed.close_buffer();
      }
      break;
    case ExCommandKind::ForceCloseBuffer:
      ed.discard_buffer();
      break;
    case ExCommandKind::SplitHorizontal:
      ed.split_horizontal();
      break;
    case ExCommandKind::SplitVertical:
      ed.split_vertical();
      break;
    case ExCommandKind::CloseWindow:
      ed.close_window();
      break;
    case ExCommandKind::Diff:
      if (cmd.argument.empty()) {
        last_error_ = "no file name";
      } else {
        ed.diff_with(cmd.argument);
      }
      break;
    case ExCommandKind::DiffOff:
      ed.diff_off();
      break;
    case ExCommandKind::DiffUpdate:
      ed.diff_update();
      break;
    case ExCommandKind::DiffThis:
      ed.diff_this();
      break;
    case ExCommandKind::DiffSync:
      ed.toggle_diff_sync_scroll();
      break;
    case ExCommandKind::Lua: {
      // Live scripting hook: runs the same zedit.set_option/map API the
      // startup config uses. Color overrides are parsed too (ConfigResult
      // always carries them) but not applied here -- core has no concept
      // of a theme, only the frontend does, and the startup-only config
      // load is the one place that bridges the two (see main.cpp). That's
      // a deliberate scope cut, not an oversight.
      ConfigResult result = eval_lua(cmd.argument);
      if (result.options.tabstop.has_value()) {
        ed.set_tabstop(*result.options.tabstop);
      }
      ed.set_normal_remap(result.normal_remap);
      if (!result.errors.empty()) {
        last_error_ = result.errors.front();
      }
      break;
    }
    case ExCommandKind::GotoLine: {
      // ":N" -- vim's line-number-only Ex command. 1-indexed like vim;
      // out-of-range values (including a digit string too long for
      // stoul to parse) clamp to the nearest valid line rather than
      // erroring, matching vim's own forgiving behavior here.
      size_t total = ed.buffer().line_count();
      size_t requested = total;
      try {
        requested = std::stoul(cmd.argument);
      } catch (const std::exception&) {
        requested = total;  // absurdly large -- treat like "go to the end"
      }
      size_t target = requested > 0 ? requested - 1 : 0;
      target = std::min(target, total > 0 ? total - 1 : 0);
      ed.set_cursor(Cursor{target, 0});
      ed.clamp_cursor_to_line();
      break;
    }
    case ExCommandKind::Unknown:
      // Never silent: an ignored ":w other.txt" looks like a save.
      last_error_ = "E492: Not an editor command: " + cmd.argument;
      break;
    case ExCommandKind::Empty:
      break;
  }

  if (ed.should_quit()) {
    return KeyResult{EditorAction::Quit};
  }
  return KeyResult{};
}

KeyResult ModeStateMachine::handle_search(KeyEvent ev, Editor& ed) {
  if (ev.key == Key::Escape) {
    command_line_buffer_.clear();
    mode_ = Mode::Normal;
    return KeyResult{};
  }
  if (ev.key == Key::Backspace) {
    if (command_line_buffer_.empty()) {
      mode_ = Mode::Normal;
    } else {
      command_line_buffer_.pop_back();
    }
    return KeyResult{};
  }
  if (ev.key == Key::Char) {
    command_line_buffer_.push_back(ev.ch);
    return KeyResult{};
  }
  if (ev.key != Key::Enter) {
    return KeyResult{};
  }

  bool forward = (line_input_prefix_ == '/');
  const std::string& pattern =
      command_line_buffer_.empty() ? ed.last_search_pattern() : command_line_buffer_;
  if (!pattern.empty()) {
    ed.set_last_search(pattern, forward);
    ed.jump_to_search(forward);
  }
  command_line_buffer_.clear();
  mode_ = Mode::Normal;
  return KeyResult{};
}

}  // namespace zedit::core

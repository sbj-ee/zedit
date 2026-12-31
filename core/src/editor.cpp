#include "zedit/core/editor.hpp"

#include "zedit/core/utf8.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

#include "zedit/core/file_io.hpp"
#include "zedit/core/recovery.hpp"
#include "zedit/core/sha256.hpp"
#include "zedit/core/languages.hpp"
#include "zedit/core/search.hpp"

namespace zedit::core {

namespace {

std::string leading_whitespace(std::string_view line) {
  size_t i = 0;
  while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
    ++i;
  }
  return std::string(line.substr(0, i));
}

}  // namespace

Editor Editor::open_file(const std::string& path) {
  Editor ed;
  // Taken before reading, so a change made while we read counts as one.
  const Baseline baseline = baseline_for_path(path);
  const std::string contents = read_file(path);
  ed.cur_buffer().content = PieceTable(contents);
  ed.set_filename(path);
  ed.refresh_abs_path_and_baseline();
  ed.cur_buffer().disk_baseline = baseline;
  ed.cur_buffer().disk_content_hash = sha256_hex(contents);
  ed.maybe_queue_recovery();
  return ed;
}

Editor Editor::new_file(const std::string& path) {
  Editor ed;
  ed.set_filename(path);
  ed.cur_buffer().abs_path = absolute_path_for_swap(path);
  ed.maybe_queue_recovery();
  return ed;
}

void Editor::set_filename(std::string path) {
  cur_buffer().filename = std::move(path);
  set_highlighter(make_highlighter_for_filename(cur_buffer().filename));
  maybe_start_lsp_for_current_buffer();
  // The git gutter cache is keyed on whatever filename it was fetched
  // for; a rename (e.g. Save As) invalidates it so the next
  // git_diff_status() call re-probes under the new name instead of
  // reusing a stale answer computed for the old one.
  cur_buffer().git_head_fetched = false;
  cur_buffer().git_head_content.reset();
  cur_buffer().git_head_lines.clear();
  cur_buffer().git_diff_cache.clear();
  cur_buffer().git_diff_revision = 0;
}

void Editor::maybe_start_lsp_for_current_buffer() {
  if (!is_cpp_filename(cur_buffer().filename)) {
    return;
  }
  if (!lsp_->running()) {
    if (!lsp_->start("clangd")) {
      return;  // clangd not installed -- no LSP features, not an error
    }
  }
  lsp_->open_document(cur_buffer().filename, cur_buffer().content.to_string());
}

size_t Editor::lsp_cursor_col() const {
  if (cursor().line >= buffer().line_count()) return cursor().col;
  return utf8_col_to_utf16(buffer().line_text(cursor().line), cursor().col);
}

std::vector<LspDiagnostic> Editor::diagnostics() const {
  std::vector<LspDiagnostic> diags = lsp_->diagnostics_for(filename());
  // Server columns are UTF-16 units; the renderer wants byte columns.
  const size_t lines = buffer().line_count();
  for (LspDiagnostic& d : diags) {
    if (d.start_line < lines) d.start_col = utf16_col_to_utf8(buffer().line_text(d.start_line), d.start_col);
    if (d.end_line < lines) d.end_col = utf16_col_to_utf8(buffer().line_text(d.end_line), d.end_col);
  }
  return diags;
}

void Editor::go_to_definition() {
  if (!lsp_->running()) {
    return;
  }
  lsp_->request_definition(filename(), cursor().line, lsp_cursor_col(),
                            [this](std::optional<LspLocation> loc) {
                              if (!loc) return;
                              open_buffer(loc->path);
                              // LSP columns are UTF-16 units; ours are bytes.
                              size_t col = 0;
                              if (loc->line < buffer().line_count()) {
                                col = utf16_col_to_utf8(buffer().line_text(loc->line), loc->col);
                              }
                              set_cursor(Cursor{loc->line, col});
                              clamp_cursor_to_line();
                            });
}

void Editor::request_hover() {
  if (!lsp_->running()) {
    return;
  }
  hover_text_.reset();
  lsp_->request_hover(filename(), cursor().line, lsp_cursor_col(),
                       [this](std::optional<std::string> text) { hover_text_ = std::move(text); });
}

size_t Editor::cursor_offset() const {
  return buffer().line_col_to_offset(cursor().line, cursor().col);
}

Cursor Editor::offset_to_cursor(size_t offset) const {
  PieceTable::LineCol lc = buffer().offset_to_line_col(offset);
  return Cursor{lc.line, lc.col};
}

size_t Editor::current_line_length() const {
  return buffer().line_text(cursor().line).size();
}

// Columns are byte offsets but always sit on a UTF-8 code point boundary.
// Outside Insert mode the cursor rests on the last character, not past it.
void Editor::clamp_cursor_to_line() {
  std::string line = buffer().line_text(cur_window().cursor.line);
  size_t max_col = (mode() == Mode::Insert) ? line.size() : utf8_prev(line, line.size());
  cur_window().cursor.col = utf8_floor(line, std::min(cur_window().cursor.col, max_col));
}

void Editor::move_left() {
  std::string line = buffer().line_text(cur_window().cursor.line);
  cur_window().cursor.col = utf8_prev(line, std::min(cur_window().cursor.col, line.size()));
}

void Editor::move_right() {
  std::string line = buffer().line_text(cur_window().cursor.line);
  size_t max_col = (mode() == Mode::Insert) ? line.size() : utf8_prev(line, line.size());
  size_t next = utf8_next(line, cur_window().cursor.col);
  if (cur_window().cursor.col < max_col && next <= max_col) {
    cur_window().cursor.col = next;
  }
}

void Editor::move_up() {
  if (cur_window().cursor.line > 0) {
    --cur_window().cursor.line;
  }
  clamp_cursor_to_line();
}

void Editor::move_down() {
  if (cur_window().cursor.line + 1 < buffer().line_count()) {
    ++cur_window().cursor.line;
  }
  clamp_cursor_to_line();
}

void Editor::insert_char(char c) {
  size_t offset = cursor_offset();
  if (c == '\n') {
    buffer().insert(offset, "\n");
    ++cur_window().cursor.line;
    cur_window().cursor.col = 0;
  } else {
    buffer().insert(offset, std::string_view(&c, 1));
    ++cur_window().cursor.col;
  }
  mark_dirty();
}

void Editor::insert_text_at_cursor(std::string_view text) {
  if (text.empty()) {
    return;
  }
  size_t offset = cursor_offset();
  buffer().insert(offset, text);
  // Same end position insert_char() would reach one byte at a time, but
  // one edit: one line-index rebuild, one reparse, one LSP change.
  set_cursor(offset_to_cursor(offset + text.size()));
  mark_dirty();
}

void Editor::backspace() {
  if (cur_window().cursor.col > 0) {
    // A whole code point, not its last byte.
    std::string line = buffer().line_text(cur_window().cursor.line);
    size_t col = std::min(cur_window().cursor.col, line.size());
    size_t prev = utf8_prev(line, col);
    size_t offset = buffer().line_start_offset(cur_window().cursor.line) + col;
    buffer().erase(offset - (col - prev), col - prev);
    cur_window().cursor.col = prev;
    mark_dirty();
  } else if (cur_window().cursor.line > 0) {
    size_t prev_line = cur_window().cursor.line - 1;
    size_t prev_len = buffer().line_text(prev_line).size();
    size_t newline_offset = buffer().line_start_offset(cur_window().cursor.line) - 1;
    buffer().erase(newline_offset, 1);
    cur_window().cursor.line = prev_line;
    cur_window().cursor.col = prev_len;
    mark_dirty();
  }
}

void Editor::open_line_below() {
  std::string indent = leading_whitespace(buffer().line_text(cur_window().cursor.line));
  size_t offset = buffer().line_start_offset(cur_window().cursor.line) + current_line_length();
  buffer().insert(offset, "\n" + indent);
  ++cur_window().cursor.line;
  cur_window().cursor.col = indent.size();
  mark_dirty();
}

void Editor::open_line_above() {
  std::string indent = leading_whitespace(buffer().line_text(cur_window().cursor.line));
  size_t offset = buffer().line_start_offset(cur_window().cursor.line);
  buffer().insert(offset, indent + "\n");
  cur_window().cursor.col = indent.size();
  mark_dirty();
}

std::string Editor::leading_whitespace_of_line(size_t line) const {
  return leading_whitespace(buffer().line_text(line));
}

bool Editor::changed_on_disk() const {
  const Buffer& buf = cur_buffer();
  if (buf.filename.empty() || buf.abs_path.empty()) {
    return false;  // no baseline was ever taken
  }
  const Baseline now = baseline_for_path(buf.filename);
  if (now == Baseline{} || now == buf.disk_baseline) {
    return false;  // deleted (saving loses nothing) or untouched
  }
  std::error_code ec;
  if (!std::filesystem::is_regular_file(buf.filename, ec)) {
    return false;  // a device or FIFO has no contents to protect
  }
  try {
    const std::string disk = read_file(buf.filename);
    // Already holding what we'd write, or only touched (still the bytes we
    // opened or last saved).
    if (disk == buf.content.to_string()) {
      return false;
    }
    if (!buf.disk_content_hash.empty() && sha256_hex(disk) == buf.disk_content_hash) {
      return false;
    }
    return true;
  } catch (const FileIoError&) {
    return true;
  }
}

void Editor::save(bool force) {
  if (filename().empty()) {
    throw FileIoError("no filename set");
  }
  if (!force && changed_on_disk()) {
    save_conflict_pending_ = true;
    throw FileChangedOnDiskError("file changed on disk since it was opened (:w! to overwrite): " +
                                 filename());
  }
  write_file(filename(), buffer().to_string());
  finish_save();
}

void Editor::finish_save() {
  save_conflict_pending_ = false;
  mode_sm_.set_error("");
  cur_buffer().dirty = false;
  cur_buffer().recovery_debounce.clear();
  refresh_abs_path_and_baseline();
  cur_buffer().disk_content_hash = sha256_hex(cur_buffer().content.to_string());
  cur_buffer().owned_swap_saved_at_ns = 0;
  clear_swap(cur_buffer().abs_path);
  if (diff_session_) {
    size_t cur_buf = current_buffer_index();
    if (cur_buf == diff_session_->buffer_a || cur_buf == diff_session_->buffer_b) {
      diff_update();
    }
  }
}

void Editor::save_as(const std::string& path) {
  if (std::optional<size_t> open = find_buffer(path); open && *open != current_buffer_index()) {
    throw FileIoError("file is already open in another buffer: " + path);
  }
  const std::string old_abs = cur_buffer().abs_path.empty()
                                  ? absolute_path_for_swap(filename())
                                  : cur_buffer().abs_path;
  const int64_t old_owned_swap = cur_buffer().owned_swap_saved_at_ns;
  // Written before the buffer is renamed: if this throws, a later save must
  // still go to the old file.
  write_file(path, buffer().to_string());
  set_filename(path);
  finish_save();
  // Path rename / Save As: drop the old key if we owned its swap.
  const std::string new_abs = cur_buffer().abs_path;
  if (!old_abs.empty() && old_abs != new_abs && old_owned_swap != 0) {
    if (auto swp = read_swap(old_abs); swp && swp->saved_at_ns == old_owned_swap) {
      clear_swap(old_abs);
    }
  }
}

// An ordinary edit on the existing PieceTable, never a new one: undo
// snapshots hold offsets into its storage and would read garbage from
// another table's.
void Editor::replace_buffer_text(std::string_view text) {
  begin_undo_group();
  buffer().erase(0, buffer().size());
  buffer().insert(0, text);
  mark_dirty();
  const size_t last_line = buffer().line_count() - 1;
  for (Window& w : windows_) {
    if (w.buffer_index == current_buffer_index() && w.cursor.line > last_line) {
      w.cursor = Cursor{last_line, 0};
    }
  }
  clamp_cursor_to_line();
}

void Editor::reload_from_disk() {
  const Baseline baseline = baseline_for_path(filename());
  replace_buffer_text(read_file(filename()));
  finish_save();  // the buffer now matches the disk, as after a save
  cur_buffer().disk_baseline = baseline;
}

void Editor::erase_range(size_t offset, size_t length) {
  if (length == 0) {
    return;
  }
  buffer().erase(offset, length);
  mark_dirty();
}

void Editor::insert_text(size_t offset, std::string_view text) {
  if (text.empty()) {
    return;
  }
  buffer().insert(offset, text);
  mark_dirty();
}

bool Editor::jump_to_search(bool forward) {
  if (last_search_pattern_.empty()) {
    return false;
  }
  std::optional<size_t> pos = forward
                                   ? search_forward(buffer(), cursor_offset(), last_search_pattern_)
                                   : search_backward(buffer(), cursor_offset(), last_search_pattern_);
  if (!pos) {
    return false;
  }
  set_cursor(offset_to_cursor(*pos));
  return true;
}

bool Editor::replace_current_match(std::string_view find, std::string_view replace_with) {
  if (find.empty()) {
    return false;
  }
  size_t offset = cursor_offset();
  if (offset + find.size() > buffer().size()) {
    return false;
  }
  if (buffer().text_range(offset, find.size()) != find) {
    return false;
  }
  begin_undo_group();
  erase_range(offset, find.size());
  insert_text(offset, replace_with);
  set_cursor(offset_to_cursor(offset + replace_with.size()));
  clamp_cursor_to_line();
  return true;
}

size_t Editor::replace_all(std::string_view find, std::string_view replace_with) {
  if (find.empty()) {
    return 0;
  }
  std::string text = buffer().to_string();
  std::vector<size_t> offsets;
  size_t pos = 0;
  while ((pos = text.find(find, pos)) != std::string::npos) {
    offsets.push_back(pos);
    pos += find.size();
  }
  if (offsets.empty()) {
    return 0;
  }
  begin_undo_group();
  // Back-to-front so earlier (not-yet-processed) offsets stay valid --
  // an edit at a later offset never shifts anything before it.
  for (auto it = offsets.rbegin(); it != offsets.rend(); ++it) {
    erase_range(*it, find.size());
    insert_text(*it, replace_with);
  }
  set_cursor(offset_to_cursor(offsets.front()));
  clamp_cursor_to_line();
  return offsets.size();
}

void Editor::sort_lines(size_t start_line, size_t end_line, bool reverse) {
  size_t total = buffer().line_count();
  if (total == 0 || start_line > end_line) {
    return;
  }
  end_line = std::min(end_line, total - 1);

  std::vector<std::string> lines;
  lines.reserve(end_line - start_line + 1);
  for (size_t l = start_line; l <= end_line; ++l) {
    lines.push_back(buffer().line_text(l));
  }
  std::stable_sort(lines.begin(), lines.end());
  if (reverse) {
    std::reverse(lines.begin(), lines.end());
  }

  // Sorting never changes how many lines there are, only their order, so
  // (unlike a linewise delete) there's no risk of leaving a dangling
  // blank line behind -- the trailing-newline convention just needs to
  // match whether this range runs through the buffer's actual end.
  bool through_end = (end_line == total - 1);
  std::string replacement;
  for (size_t i = 0; i < lines.size(); ++i) {
    replacement += lines[i];
    if (i + 1 < lines.size() || !through_end) {
      replacement += '\n';
    }
  }

  size_t erase_start = buffer().line_start_offset(start_line);
  size_t erase_end = through_end ? buffer().size() : buffer().line_start_offset(end_line + 1);

  begin_undo_group();
  erase_range(erase_start, erase_end - erase_start);
  insert_text(erase_start, replacement);
  set_cursor(Cursor{start_line, 0});
  clamp_cursor_to_line();
}

void Editor::begin_undo_group() {
  cur_buffer().undo_stack.push_back(UndoEntry{buffer().snapshot(), cursor()});
  cur_buffer().redo_stack.clear();
}

void Editor::undo() {
  if (cur_buffer().undo_stack.empty()) {
    return;
  }
  cur_buffer().redo_stack.push_back(UndoEntry{buffer().snapshot(), cursor()});
  UndoEntry entry = std::move(cur_buffer().undo_stack.back());
  cur_buffer().undo_stack.pop_back();
  buffer().restore(std::move(entry.buffer_snapshot));
  cur_window().cursor = entry.cursor;
  mark_dirty();
}

void Editor::redo() {
  if (cur_buffer().redo_stack.empty()) {
    return;
  }
  cur_buffer().undo_stack.push_back(UndoEntry{buffer().snapshot(), cursor()});
  UndoEntry entry = std::move(cur_buffer().redo_stack.back());
  cur_buffer().redo_stack.pop_back();
  buffer().restore(std::move(entry.buffer_snapshot));
  cur_window().cursor = entry.cursor;
  mark_dirty();
}

void Editor::switch_window_to_buffer(size_t index) {
  cur_buffer().last_cursor = cur_window().cursor;
  cur_window().buffer_index = index;

  Cursor restored = buffers_[index].last_cursor;
  size_t line_count = buffers_[index].content.line_count();
  size_t max_line = line_count > 0 ? line_count - 1 : 0;
  restored.line = std::min(restored.line, max_line);
  cur_window().cursor = restored;
  clamp_cursor_to_line();
}

void Editor::switch_to_buffer(size_t index) {
  if (index < buffers_.size()) {
    switch_window_to_buffer(index);
  }
}

void Editor::next_buffer() {
  if (!buffers_.empty()) {
    switch_window_to_buffer((cur_window().buffer_index + 1) % buffers_.size());
  }
}

void Editor::prev_buffer() {
  if (!buffers_.empty()) {
    switch_window_to_buffer((cur_window().buffer_index + buffers_.size() - 1) % buffers_.size());
  }
}

void Editor::close_buffer() {
  if (dirty()) {
    return;
  }
  discard_buffer();
}

void Editor::discard_buffer() {
  size_t closing = cur_window().buffer_index;
  save_conflict_pending_ = false;
  discard_swap(buffers_[closing]);

  if (buffers_.size() <= 1) {
    buffers_[0] = Buffer{};
    for (Window& w : windows_) {
      w.buffer_index = 0;
      w.cursor = Cursor{};
      w.top_row = 0;
    }
    diff_session_.reset();
    return;
  }

  // Land on the next buffer in the list (wrapping), same relationship
  // next_buffer() has to the buffer list -- every window currently
  // showing the buffer being closed moves there too, done before erasing
  // so `closing`'s and the fallback's indices are still both valid.
  size_t fallback = (closing + 1) % buffers_.size();
  size_t saved_current = current_window_;
  for (size_t i = 0; i < windows_.size(); ++i) {
    if (windows_[i].buffer_index == closing) {
      current_window_ = i;
      switch_window_to_buffer(fallback);
    }
  }
  current_window_ = saved_current;

  buffers_.erase(buffers_.begin() + static_cast<std::ptrdiff_t>(closing));

  // Every window's (and the diff pair's) buffer_index past `closing` just
  // shifted down by one.
  for (Window& w : windows_) {
    if (w.buffer_index > closing) --w.buffer_index;
  }
  if (diff_session_) {
    if (diff_session_->buffer_a == closing || diff_session_->buffer_b == closing) {
      diff_off();
    } else {
      if (diff_session_->buffer_a > closing) --diff_session_->buffer_a;
      if (diff_session_->buffer_b > closing) --diff_session_->buffer_b;
    }
  }
}

std::optional<size_t> Editor::find_buffer(const std::string& path) const {
  // The canonical path, so "a.txt", "./a.txt", "/full/a.txt" and a symlink
  // to it are one buffer: two would each save over the other's edits.
  const std::string abs = absolute_path_for_swap(path);
  for (size_t i = 0; i < buffers_.size(); ++i) {
    const Buffer& buf = buffers_[i];
    if (buf.filename == path) {
      return i;
    }
    if (!abs.empty() && !buf.filename.empty() &&
        (buf.abs_path.empty() ? absolute_path_for_swap(buf.filename) : buf.abs_path) == abs) {
      return i;
    }
  }
  return std::nullopt;
}

void Editor::open_buffer(const std::string& path) {
  if (std::optional<size_t> open = find_buffer(path)) {
    switch_window_to_buffer(*open);
    return;
  }

  Buffer buf;
  const Baseline baseline = baseline_for_path(path);  // before reading, as in open_file()
  std::string disk_hash;
  try {
    std::string contents = read_file(path);
    disk_hash = sha256_hex(contents);
    buf.content = PieceTable(std::move(contents));
  } catch (const FileUnreadableError&) {
    // Propagate to the caller rather than falling through to the "new
    // file" handling below: silently substituting an empty buffer here
    // would still attach the real file's name to it, so a later save
    // would overwrite the original file with nothing.
    throw;
  } catch (const FileIoError&) {
    // New file: start empty, same as vim's ":e newfile.txt".
  }
  buffers_.push_back(std::move(buf));
  switch_window_to_buffer(buffers_.size() - 1);
  set_filename(path);
  refresh_abs_path_and_baseline();
  cur_buffer().disk_baseline = baseline;
  cur_buffer().disk_content_hash = std::move(disk_hash);
  maybe_queue_recovery();
}

bool Editor::any_dirty() const { return first_dirty_buffer().has_value(); }

std::optional<size_t> Editor::first_dirty_buffer() const {
  for (size_t i = 0; i < buffers_.size(); ++i) {
    if (buffers_[i].dirty) {
      return i;
    }
  }
  return std::nullopt;
}

void Editor::ask_quit() {
  if (any_dirty()) {
    quit_prompt_pending_ = true;
  } else {
    quit_prompt_pending_ = false;
    request_quit();
  }
}

void Editor::discard_all_and_quit() {
  for (Buffer& buf : buffers_) {
    discard_swap(buf);
  }
  quit_prompt_pending_ = false;
  request_quit();
}

void Editor::new_buffer() {
  buffers_.emplace_back();
  switch_window_to_buffer(buffers_.size() - 1);
}

void Editor::do_split(SplitLayout requested) {
  if (split_layout_ == SplitLayout::Single) {
    split_layout_ = requested;
  }
  size_t insert_pos = current_window_ + 1;
  Window new_window = windows_[current_window_];
  windows_.insert(windows_.begin() + static_cast<std::ptrdiff_t>(insert_pos), new_window);
  if (diff_session_) {
    if (diff_session_->window_a >= insert_pos) ++diff_session_->window_a;
    if (diff_session_->window_b >= insert_pos) ++diff_session_->window_b;
  }
  ++current_window_;
}

void Editor::split_horizontal() { do_split(SplitLayout::Stacked); }
void Editor::split_vertical() { do_split(SplitLayout::SideBySide); }

void Editor::next_window() {
  if (!windows_.empty()) {
    current_window_ = (current_window_ + 1) % windows_.size();
  }
}

void Editor::close_window() {
  if (windows_.size() <= 1) {
    return;
  }
  size_t closing_win = current_window_;
  if (diff_session_) {
    if (closing_win == diff_session_->window_a || closing_win == diff_session_->window_b) {
      diff_off();
    } else {
      if (diff_session_->window_a > closing_win) --diff_session_->window_a;
      if (diff_session_->window_b > closing_win) --diff_session_->window_b;
    }
  }
  windows_.erase(windows_.begin() + static_cast<std::ptrdiff_t>(closing_win));
  if (current_window_ >= windows_.size()) {
    current_window_ = windows_.size() - 1;
  }
  if (windows_.size() == 1) {
    split_layout_ = SplitLayout::Single;
    diff_session_.reset();
  }
}

namespace {
std::vector<std::string> buffer_lines(const PieceTable& content) {
  std::vector<std::string> lines;
  size_t count = content.line_count();
  lines.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    lines.push_back(content.line_text(i));
  }
  return lines;
}
}  // namespace

namespace {

size_t clamp_row_delta(size_t current, std::ptrdiff_t delta, size_t max_row) {
  if (delta >= 0) {
    size_t add = static_cast<size_t>(delta);
    if (add >= max_row || current >= max_row - add) {
      return max_row;
    }
    return current + add;
  }
  size_t sub = static_cast<size_t>(-(delta + 1)) + 1;
  return sub >= current ? 0 : current - sub;
}

}  // namespace

size_t Editor::window_top_row(size_t window_index) const {
  if (window_index >= windows_.size()) return 0;
  return windows_[window_index].top_row;
}

void Editor::set_window_top_row(size_t window_index, size_t row) {
  if (window_index >= windows_.size()) return;
  size_t max_row = window_max_top_row(window_index);
  windows_[window_index].top_row = std::min(row, max_row);
}

size_t Editor::window_max_top_row(size_t window_index) const {
  if (window_index >= windows_.size()) return 0;
  if (is_diff_window(window_index) && !diff_session_->aligned.timed_out &&
      !diff_session_->aligned.rows.empty()) {
    return diff_session_->aligned.rows.size() - 1;
  }
  size_t lines = buffers_[windows_[window_index].buffer_index].content.line_count();
  return lines > 0 ? lines - 1 : 0;
}

size_t Editor::cursor_visual_row(size_t window_index) const {
  if (window_index >= windows_.size()) return 0;
  size_t line = windows_[window_index].cursor.line;
  if (is_diff_window(window_index) && !diff_session_->aligned.timed_out) {
    const auto& map = (window_index == diff_session_->window_a)
                          ? diff_session_->aligned.left_line_to_row
                          : diff_session_->aligned.right_line_to_row;
    if (!map.empty()) {
      return map[std::min(line, map.size() - 1)];
    }
  }
  return line;
}

void Editor::scroll_window_by(size_t window_index, std::ptrdiff_t delta, size_t max_row) {
  if (window_index >= windows_.size() || delta == 0) return;
  windows_[window_index].top_row =
      clamp_row_delta(windows_[window_index].top_row, delta, max_row);

  if (diff_sync_scroll() && is_diff_window(window_index)) {
    size_t partner = (window_index == diff_session_->window_a) ? diff_session_->window_b
                                                               : diff_session_->window_a;
    if (partner < windows_.size() && partner != window_index) {
      size_t partner_max = window_max_top_row(partner);
      windows_[partner].top_row =
          clamp_row_delta(windows_[partner].top_row, delta, partner_max);
    }
  }
}

void Editor::ensure_cursor_visible(size_t window_index, size_t visible_rows) {
  if (window_index >= windows_.size()) return;
  size_t cursor_row = cursor_visual_row(window_index);
  size_t old_top = windows_[window_index].top_row;
  size_t new_top = old_top;
  if (cursor_row < new_top) {
    new_top = cursor_row;
  } else if (visible_rows > 0 && cursor_row >= new_top + visible_rows) {
    new_top = cursor_row - visible_rows + 1;
  }
  size_t max_row = window_max_top_row(window_index);
  new_top = std::min(new_top, max_row);
  if (new_top == old_top) return;

  windows_[window_index].top_row = new_top;
  if (diff_sync_scroll() && is_diff_window(window_index)) {
    size_t partner = (window_index == diff_session_->window_a) ? diff_session_->window_b
                                                               : diff_session_->window_a;
    if (partner < windows_.size() && partner != window_index) {
      std::ptrdiff_t delta =
          static_cast<std::ptrdiff_t>(new_top) - static_cast<std::ptrdiff_t>(old_top);
      size_t partner_max = window_max_top_row(partner);
      windows_[partner].top_row =
          clamp_row_delta(windows_[partner].top_row, delta, partner_max);
    }
  }
}

void Editor::recompute_diff(const DiffOptions& options, bool reset_scroll) {
  if (!diff_session_) return;
  DiffSession& ds = *diff_session_;
  const PieceTable& buf_a = buffers_[ds.buffer_a].content;
  const PieceTable& buf_b = buffers_[ds.buffer_b].content;

  ds.aligned = compute_aligned_diff(buffer_lines(buf_a), buffer_lines(buf_b), options);
  ds.rev_a = buf_a.revision();
  ds.rev_b = buf_b.revision();

  if (ds.aligned.timed_out) {
    mode_sm_.set_error("Diff timed out (files too large or different); highlighting skipped");
  } else if (mode_sm_.last_error().rfind("Diff timed out", 0) == 0) {
    mode_sm_.set_error("");
  }

  if (reset_scroll) {
    windows_[ds.window_a].top_row = 0;
    windows_[ds.window_b].top_row = 0;
  } else {
    windows_[ds.window_a].top_row =
        std::min(windows_[ds.window_a].top_row, window_max_top_row(ds.window_a));
    windows_[ds.window_b].top_row =
        std::min(windows_[ds.window_b].top_row, window_max_top_row(ds.window_b));
  }
}

void Editor::diff_with(const std::string& path, const DiffOptions& options) {
  if (is_binary_content(cur_buffer().content.to_string())) {
    mode_sm_.set_error("Cannot compare binary file");
    return;
  }

  // Sniff target before splitting so a binary or too-large file never leaves
  // an unwanted empty split pane behind.
  if (std::optional<size_t> open = path.empty() ? std::nullopt : find_buffer(path)) {
    if (is_binary_content(buffers_[*open].content.to_string())) {
      mode_sm_.set_error("Cannot compare binary file: " + path);
      return;
    }
  } else if (!path.empty()) {
    try {
      std::string raw = read_file(path);
      if (is_binary_content(raw)) {
        mode_sm_.set_error("Cannot compare binary file: " + path);
        return;
      }
    } catch (const FileUnreadableError& e) {
      mode_sm_.set_error(e.what());
      return;
    } catch (const FileIoError&) {
      // Non-existent path: open_buffer() will create an empty buffer with that
      // name, which is not binary.
    }
  }

  size_t original_window = current_window_;
  size_t original_buffer = cur_window().buffer_index;
  size_t other_window = 0;

  if (diff_session_ && windows_.size() == 2) {
    // Already comparing with exactly one other pane -- swap what's
    // shown in that pane for the newly picked file instead of splitting
    // again.
    other_window = (original_window == 0) ? 1 : 0;
    set_current_window(other_window);
    open_buffer(path);
  } else {
    split_vertical();
    other_window = current_window_;
    open_buffer(path);
  }

  size_t other_buffer = cur_window().buffer_index;
  DiffSession session;
  session.window_a = original_window;
  session.window_b = other_window;
  session.buffer_a = original_buffer;
  session.buffer_b = other_buffer;
  session.sync_scroll = true;
  diff_session_ = std::move(session);
  recompute_diff(options, /*reset_scroll=*/true);
}

void Editor::diff_this(const DiffOptions& options) {
  if (windows_.size() < 2) {
    mode_sm_.set_error("Need at least two windows for :diffthis");
    return;
  }
  size_t win_a = (windows_.size() == 2) ? 0 : current_window_;
  size_t win_b = (windows_.size() == 2) ? 1 : (current_window_ + 1) % windows_.size();
  size_t buf_a = windows_[win_a].buffer_index;
  size_t buf_b = windows_[win_b].buffer_index;

  if (is_binary_content(buffers_[buf_a].content.to_string()) ||
      is_binary_content(buffers_[buf_b].content.to_string())) {
    mode_sm_.set_error("Cannot compare binary file");
    return;
  }

  DiffSession session;
  session.window_a = win_a;
  session.window_b = win_b;
  session.buffer_a = buf_a;
  session.buffer_b = buf_b;
  session.sync_scroll = true;
  diff_session_ = std::move(session);
  recompute_diff(options, /*reset_scroll=*/true);
}

void Editor::diff_off() {
  if (!diff_session_) return;
  // Convert aligned visual top_row back to a valid buffer line for each pane
  // so exiting compare mode doesn't leave top_row past EOF.
  auto restore_top = [&](size_t win_idx, bool is_left) {
    if (win_idx >= windows_.size()) return;
    size_t lines = buffers_[windows_[win_idx].buffer_index].content.line_count();
    size_t max_line = lines > 0 ? lines - 1 : 0;
    const auto& rows = diff_session_->aligned.rows;
    size_t row = windows_[win_idx].top_row;
    if (!diff_session_->aligned.timed_out && row < rows.size()) {
      for (size_t r = row; r < rows.size(); ++r) {
        const auto& opt = is_left ? rows[r].left_line : rows[r].right_line;
        if (opt.has_value()) {
          windows_[win_idx].top_row = std::min(*opt, max_line);
          return;
        }
      }
    }
    windows_[win_idx].top_row = std::min(row, max_line);
  };
  restore_top(diff_session_->window_a, true);
  restore_top(diff_session_->window_b, false);
  diff_session_.reset();
}

void Editor::diff_update(const DiffOptions& options) {
  if (!diff_session_) {
    mode_sm_.set_error("Not in diff mode");
    return;
  }
  const DiffSession& ds = *diff_session_;
  if (is_binary_content(buffers_[ds.buffer_a].content.to_string()) ||
      is_binary_content(buffers_[ds.buffer_b].content.to_string())) {
    diff_off();
    mode_sm_.set_error("Cannot compare binary file");
    return;
  }
  recompute_diff(options, /*reset_scroll=*/false);
}

bool Editor::is_diff_window(size_t window_index) const {
  if (!diff_session_ || window_index >= windows_.size()) return false;
  return window_index == diff_session_->window_a || window_index == diff_session_->window_b;
}

bool Editor::diff_window_is_left(size_t window_index) const {
  return diff_session_.has_value() && window_index == diff_session_->window_a;
}

bool Editor::is_diff_stale() const {
  if (!diff_session_) return false;
  return buffers_[diff_session_->buffer_a].content.revision() != diff_session_->rev_a ||
         buffers_[diff_session_->buffer_b].content.revision() != diff_session_->rev_b;
}

bool Editor::is_diff_timed_out() const {
  return diff_session_.has_value() && diff_session_->aligned.timed_out;
}

const AlignedDiff* Editor::aligned_diff() const {
  if (!diff_session_ || diff_session_->aligned.timed_out) return nullptr;
  return &diff_session_->aligned;
}

bool Editor::diff_sync_scroll() const {
  return diff_session_.has_value() && diff_session_->sync_scroll;
}

void Editor::set_diff_sync_scroll(bool enabled) {
  if (diff_session_) {
    diff_session_->sync_scroll = enabled;
  }
}

void Editor::toggle_diff_sync_scroll() {
  if (diff_session_) {
    diff_session_->sync_scroll = !diff_session_->sync_scroll;
  }
}

bool Editor::next_diff_hunk(int count) {
  if (!diff_session_ || diff_session_->aligned.timed_out || !is_diff_window(current_window_)) {
    return false;
  }
  count = std::max(count, 1);
  const auto& hunks = diff_session_->aligned.hunks;
  size_t cur_row = cursor_visual_row(current_window_);

  const DiffHunk* target = nullptr;
  int seen = 0;
  for (const DiffHunk& h : hunks) {
    if (h.start_row > cur_row) {
      target = &h;
      if (++seen == count) break;
    }
  }
  if (!target) {
    mode_sm_.set_error("no more changes");
    return false;
  }

  bool is_left = (current_window_ == diff_session_->window_a);
  std::optional<size_t> target_line = is_left ? target->left_start_line : target->right_start_line;
  size_t max_line = buffer().line_count() > 0 ? buffer().line_count() - 1 : 0;
  size_t line = target_line ? std::min(*target_line, max_line) : 0;
  set_cursor(Cursor{line, 0});
  clamp_cursor_to_line();
  if (mode_sm_.last_error() == "no more changes") {
    mode_sm_.set_error("");
  }

  size_t scroll_top = target->start_row > 3 ? target->start_row - 3 : 0;
  size_t max_top = window_max_top_row(current_window_);
  scroll_top = std::min(scroll_top, max_top);
  windows_[current_window_].top_row = scroll_top;
  if (diff_session_->sync_scroll) {
    size_t partner = is_left ? diff_session_->window_b : diff_session_->window_a;
    if (partner < windows_.size()) {
      windows_[partner].top_row = std::min(scroll_top, window_max_top_row(partner));
    }
  }
  return true;
}

bool Editor::prev_diff_hunk(int count) {
  if (!diff_session_ || diff_session_->aligned.timed_out || !is_diff_window(current_window_)) {
    return false;
  }
  count = std::max(count, 1);
  const auto& hunks = diff_session_->aligned.hunks;
  size_t cur_row = cursor_visual_row(current_window_);

  const DiffHunk* target = nullptr;
  int seen = 0;
  for (size_t idx = hunks.size(); idx-- > 0;) {
    if (hunks[idx].start_row < cur_row) {
      target = &hunks[idx];
      if (++seen == count) break;
    }
  }
  if (!target) {
    mode_sm_.set_error("no more changes");
    return false;
  }

  bool is_left = (current_window_ == diff_session_->window_a);
  std::optional<size_t> target_line = is_left ? target->left_start_line : target->right_start_line;
  size_t max_line = buffer().line_count() > 0 ? buffer().line_count() - 1 : 0;
  size_t line = target_line ? std::min(*target_line, max_line) : 0;
  set_cursor(Cursor{line, 0});
  clamp_cursor_to_line();
  if (mode_sm_.last_error() == "no more changes") {
    mode_sm_.set_error("");
  }

  size_t scroll_top = target->start_row > 3 ? target->start_row - 3 : 0;
  size_t max_top = window_max_top_row(current_window_);
  scroll_top = std::min(scroll_top, max_top);
  windows_[current_window_].top_row = scroll_top;
  if (diff_session_->sync_scroll) {
    size_t partner = is_left ? diff_session_->window_b : diff_session_->window_a;
    if (partner < windows_.size()) {
      windows_[partner].top_row = std::min(scroll_top, window_max_top_row(partner));
    }
  }
  return true;
}

std::vector<DiffLineStatus> Editor::diff_status_for_window(size_t window_index) const {
  if (!is_diff_window(window_index) || diff_session_->aligned.timed_out) {
    return {};
  }
  bool is_left = (window_index == diff_session_->window_a);
  const auto& line_map = is_left ? diff_session_->aligned.left_line_to_row
                                 : diff_session_->aligned.right_line_to_row;
  std::vector<DiffLineStatus> out(line_map.size(), DiffLineStatus::Unchanged);
  for (const AlignedDiffRow& row : diff_session_->aligned.rows) {
    const auto& line = is_left ? row.left_line : row.right_line;
    if (line.has_value() && *line < out.size()) {
      out[*line] = is_left ? row.left_status : row.right_status;
    }
  }
  return out;
}

const std::vector<DiffLineStatus>& Editor::git_diff_status() {
  static const std::vector<DiffLineStatus> kNone;
  Buffer& buf = cur_buffer();
  if (!buf.git_head_fetched) {
    buf.git_head_fetched = true;
    buf.git_diff_revision = 0;
    buf.git_diff_cache.clear();
    if (!buf.filename.empty()) {
      buf.git_head_content = git_head_content(buf.filename);
      if (buf.git_head_content) {
        buf.git_head_lines = buffer_lines(PieceTable(*buf.git_head_content));
      }
    }
  }
  if (!buf.git_head_content) {
    return kNone;
  }
  // Called every frame by the gutter: recompute only after an edit.
  if (buf.git_diff_revision != buf.content.revision()) {
    buf.git_diff_cache = diff_lines(buf.git_head_lines, buffer_lines(buf.content)).right;
    buf.git_diff_revision = buf.content.revision();
  }
  return buf.git_diff_cache;
}


void Editor::refresh_abs_path_and_baseline() {
  if (filename().empty()) {
    cur_buffer().abs_path.clear();
    cur_buffer().disk_baseline = Baseline{};
    return;
  }
  cur_buffer().abs_path = absolute_path_for_swap(filename());
  cur_buffer().disk_baseline = baseline_for_path(cur_buffer().abs_path);
}

void Editor::maybe_queue_recovery() {
  if (cur_buffer().abs_path.empty()) {
    return;
  }
  if (auto offer = consider_recovery(cur_buffer().abs_path, buffer().to_string())) {
    pending_recoveries_.push_back(std::move(*offer));
  }
}

void Editor::accept_recovery() {
  if (pending_recoveries_.empty()) {
    return;
  }
  const RecoveryOffer offer = std::move(pending_recoveries_.front());
  pending_recoveries_.pop_front();
  std::optional<size_t> index = find_buffer(offer.path);
  if (!index) {
    return;  // its buffer was closed; the swap stays for the next open
  }
  if (current_buffer_index() != *index) {
    // Prefer a window already showing it (e.g. the other diff pane) over
    // changing what the current one shows.
    auto shows = [&](const Window& w) { return w.buffer_index == *index; };
    auto win = std::find_if(windows_.begin(), windows_.end(), shows);
    if (win != windows_.end()) {
      current_window_ = static_cast<size_t>(win - windows_.begin());
    } else {
      switch_window_to_buffer(*index);
    }
  }
  // Keep swap until a later successful save (second-crash safety).
  replace_buffer_text(offer.content);
  cur_buffer().owned_swap_saved_at_ns = offer.saved_at_ns;
  set_cursor(Cursor{});
  clamp_cursor_to_line();
}

void Editor::discard_recovery() {
  if (pending_recoveries_.empty()) {
    return;
  }
  clear_swap(pending_recoveries_.front().path);
  pending_recoveries_.pop_front();
}

void Editor::write_buffer_swap(Buffer& buf) {
  if (buf.filename.empty() || !buf.dirty) {
    return;
  }
  if (buf.abs_path.empty()) {
    buf.abs_path = absolute_path_for_swap(buf.filename);
    buf.disk_baseline = baseline_for_path(buf.abs_path);
  }
  int64_t saved_at = 0;
  if (write_swap_atomic(buf.abs_path, buf.content.to_string(), buf.disk_baseline, &saved_at)) {
    buf.owned_swap_saved_at_ns = saved_at;
  }
}

// The user chose to drop this buffer's changes, so don't offer them back.
// Only delete a swap file that this buffer actually wrote (or recovered from),
// and still matches its timestamp, so we never delete another instance's swap.
void Editor::discard_swap(Buffer& buf) {
  buf.recovery_debounce.clear();
  if (!buf.dirty || buf.filename.empty() || buf.owned_swap_saved_at_ns == 0) {
    return;
  }
  const std::string abs =
      buf.abs_path.empty() ? absolute_path_for_swap(buf.filename) : buf.abs_path;
  if (auto swp = read_swap(abs); swp && swp->saved_at_ns == buf.owned_swap_saved_at_ns) {
    clear_swap(abs);
  }
  buf.owned_swap_saved_at_ns = 0;
}

void Editor::poll_recovery() {
  for (Buffer& buf : buffers_) {
    if (!buf.recovery_debounce.poll()) {
      continue;
    }
    write_buffer_swap(buf);
  }
}

void Editor::flush_recovery() {
  for (Buffer& buf : buffers_) {
    if (!buf.recovery_debounce.armed()) {
      continue;
    }
    buf.recovery_debounce.clear();
    write_buffer_swap(buf);
  }
}

}  // namespace zedit::core

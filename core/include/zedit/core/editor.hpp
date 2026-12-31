#pragma once

#include <algorithm>
#include <array>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "zedit/core/cursor.hpp"
#include "zedit/core/diff.hpp"
#include "zedit/core/git_diff.hpp"
#include "zedit/core/highlight.hpp"
#include "zedit/core/languages.hpp"
#include "zedit/core/lsp.hpp"
#include "zedit/core/mode.hpp"
#include "zedit/core/mode_state_machine.hpp"
#include "zedit/core/piece_table.hpp"
#include "zedit/core/registers.hpp"
#include "zedit/core/recovery.hpp"

namespace zedit::core {

enum class SplitLayout { Single, Stacked, SideBySide };

// Facade tying the buffer, cursor, and modal state machine together. This is
// the API surface both the GUI frontend and headless unit tests drive.
//
// Editor can hold multiple open buffers (:e, :bn, :bp) and multiple windows
// (:sp, :vsp) -- a window is a viewport (cursor position) onto some buffer;
// several windows can view the same buffer independently, or different
// buffers. Every method below that touches "the buffer" or "the cursor" --
// buffer(), cursor(), filename(), dirty(), save(), undo()/redo(), etc. --
// operates on whichever window/buffer is current, so existing callers
// (ModeStateMachine, the operator functions, the frontend) needed no
// changes when multi-buffer or multi-window support was added: the
// frontend renders N panes by temporarily calling set_current_window(i)
// for each one and reusing the same single-window rendering code. Undo
// history and the syntax highlighter live on the buffer (shared by every
// window viewing it); the cursor lives on the window. Registers, search
// state, and the modal state machine are shared across everything,
// matching vim: switching buffers or windows doesn't clear your registers.
class Editor {
 public:
  Editor() = default;
  static Editor open_file(const std::string& path);
  // An empty buffer for a path that doesn't exist yet (`ze newfile.txt`).
  static Editor new_file(const std::string& path);

  KeyResult handle_key(KeyEvent ev) { return mode_sm_.handle_key(ev, *this); }

  PieceTable& buffer() { return cur_buffer().content; }
  const PieceTable& buffer() const { return cur_buffer().content; }

  Cursor cursor() const { return cur_window().cursor; }
  void set_cursor(Cursor c) { cur_window().cursor = c; }
  size_t cursor_offset() const;
  Cursor offset_to_cursor(size_t offset) const;

  Mode mode() const { return mode_sm_.mode(); }
  const std::string& command_line_buffer() const {
    return mode_sm_.command_line_buffer();
  }
  char line_input_prefix() const { return mode_sm_.line_input_prefix(); }
  const std::string& last_error() const { return mode_sm_.last_error(); }
  // Puts an error (e.g. a failed save from a menu) on the status line.
  void report_error(std::string message) { mode_sm_.set_error(std::move(message)); }
  Cursor visual_anchor() const { return mode_sm_.visual_anchor(); }

  // Vim (default) vs Gedit editing style -- see EditingStyle's own doc
  // comment and ModeStateMachine::handle_gedit_key() for what Gedit
  // style actually changes.
  EditingStyle editing_style() const { return mode_sm_.editing_style(); }
  void set_editing_style(EditingStyle style) { mode_sm_.set_editing_style(style); }

  const std::string& filename() const { return cur_buffer().filename; }
  // Also re-picks the syntax highlighter to match the new filename's
  // extension (e.g. starting an empty buffer destined for "foo.cpp").
  void set_filename(std::string path);

  bool dirty() const { return cur_buffer().dirty; }
  bool should_quit() const { return should_quit_; }
  void request_quit() { should_quit_ = true; }
  // True if ANY open buffer (not just the current one) has unsaved changes.
  bool any_dirty() const;
  // Index of the first buffer with unsaved changes, if any.
  std::optional<size_t> first_dirty_buffer() const;
  // The user-facing quit paths (File > Quit, Cmd-Q, the window close button):
  // quits at once when every buffer is clean; otherwise it doesn't quit but
  // raises quit_prompt_pending(), which the frontend answers with a
  // Save / Don't Save / Cancel prompt per dirty buffer. request_quit() is the
  // unconditional form (an update restart); discard_all_and_quit() also
  // deletes the dirty buffers' swaps, so deliberately dropped changes aren't
  // offered for recovery later (":q!", "Discard All & Quit").
  void ask_quit();
  void discard_all_and_quit();
  bool quit_prompt_pending() const { return quit_prompt_pending_; }
  void cancel_quit_prompt() { quit_prompt_pending_ = false; }

  // Throws FileChangedOnDiskError, writing nothing, if the file was changed
  // by something else since it was opened or last saved. That also raises
  // save_conflict_pending(), which the frontend answers with an Overwrite /
  // Reload / Cancel prompt. `force` (":w!") overwrites regardless.
  void save(bool force = false);
  // Throws FileIoError if another buffer already has `path` open. If it
  // throws, the buffer keeps its old name.
  void save_as(const std::string& path);
  bool save_conflict_pending() const { return save_conflict_pending_; }
  void cancel_save_conflict() { save_conflict_pending_ = false; }
  // Replaces the buffer with the file's current contents (undoable).
  void reload_from_disk();

  // Cursor motion, clamped per the current mode's valid column range
  // (Normal mode sits on a character; Insert mode may sit one past the
  // last character).
  void move_left();
  void move_right();
  void move_up();
  void move_down();
  void clamp_cursor_to_line();

  // Editing operations used by the mode state machine's Insert handling.
  void insert_char(char c);
  // Inserts `text` at the cursor and leaves the cursor after it, exactly
  // like insert_char() per byte, but as a single edit (paste, dot-repeat).
  void insert_text_at_cursor(std::string_view text);
  void backspace();
  void open_line_below();
  void open_line_above();
  // The leading spaces/tabs of `line`, used for auto-indent -- both
  // open_line_below/above and Insert mode's Enter key copy the current
  // line's indentation onto the new line.
  std::string leading_whitespace_of_line(size_t line) const;

  // General-purpose range edits used by operator (d/y/c/x/p) execution.
  void erase_range(size_t offset, size_t length);
  void insert_text(size_t offset, std::string_view text);
  size_t current_line_length() const;

  // Registers populated by delete/change/yank and consumed by paste. `name`
  // 0 means the unnamed register (the default target). A named register
  // ('a'-'z') also updates the unnamed register, matching vim: "ayy then a
  // bare p pastes what you just yanked, register prefix or not.
  const RegisterContent& unnamed_register() const { return unnamed_register_; }
  void set_unnamed_register(std::string text, bool linewise) {
    unnamed_register_ = RegisterContent{std::move(text), linewise};
    push_unnamed_to_clipboard();
  }
  const RegisterContent& register_content(char name) const {
    if (name == 0) return unnamed_register_;
    return named_registers_[static_cast<size_t>(name - 'a')];
  }
  void set_register(char name, std::string text, bool linewise) {
    if (name == 0) {
      set_unnamed_register(std::move(text), linewise);
      return;
    }
    named_registers_[static_cast<size_t>(name - 'a')] = RegisterContent{text, linewise};
    set_unnamed_register(std::move(text), linewise);
  }

  // Bridges the unnamed register to the desktop's system clipboard, like
  // vim's clipboard=unnamedplus. Core stays platform-free: the frontend
  // supplies read/write callbacks (GLFW via ImGui; on macOS reads go
  // through NSPasteboard so HTML/RTF-only copies still paste as plain text,
  // see clipboard_text.hpp), and headless tests
  // leave them unset or supply fakes. Every write to the unnamed register
  // is pushed out through `write`; paste calls sync_unnamed_from_clipboard()
  // first, so text copied in another app is what the next unnamed paste
  // inserts. Named registers ("ap) never touch the clipboard.
  struct ClipboardBridge {
    std::function<std::optional<std::string>()> read;
    std::function<void(const std::string&)> write;
  };
  void set_clipboard_bridge(ClipboardBridge bridge) { clipboard_ = std::move(bridge); }

  // Adopts the system clipboard's text into the unnamed register if it
  // changed since zedit last wrote or read it. Unchanged text (zedit's
  // own yank round-tripping) keeps the register as-is, preserving its
  // linewise flag; foreign text is linewise only if it ends in a newline,
  // matching how vim treats the "+ register.
  void sync_unnamed_from_clipboard() {
    if (!clipboard_.read) return;
    std::optional<std::string> text = clipboard_.read();
    if (!text || text->empty() || *text == last_clipboard_text_) return;
    last_clipboard_text_ = *text;
    bool linewise = text->back() == '\n';
    unnamed_register_ = RegisterContent{std::move(*text), linewise};
  }

  // Whether an unnamed paste (p, Ctrl-P/Ctrl-V, Edit > Paste) would insert
  // anything: the clipboard bridge offers non-empty text, or the unnamed
  // register holds zedit's own last yank. Asks the bridge's same `read`
  // that sync_unnamed_from_clipboard() uses, so Edit > Paste's enabled state
  // and the paste key can't disagree about what's on the clipboard. Doesn't
  // adopt the clipboard text into the register.
  bool can_paste() const {
    if (clipboard_.read) {
      std::optional<std::string> text = clipboard_.read();
      if (text && !text->empty()) return true;
    }
    return !unnamed_register_.text.empty();
  }

  // Runs `fn` (an edit that deletes via the operator machinery) without
  // it clobbering the unnamed register or the system clipboard -- for
  // gedit style's type/paste-over-selection, where a GUI editor never
  // treats the replaced text as copied.
  template <typename Fn>
  void preserving_unnamed_register(Fn&& fn) {
    RegisterContent saved = unnamed_register_;
    std::string saved_clipboard_text = last_clipboard_text_;
    bool was_suppressed = clipboard_push_suppressed_;
    clipboard_push_suppressed_ = true;
    fn();
    clipboard_push_suppressed_ = was_suppressed;
    unnamed_register_ = std::move(saved);
    last_clipboard_text_ = std::move(saved_clipboard_text);
  }

  // Each undo-able user action snapshots buffer + cursor state once via
  // begin_undo_group() before mutating; undo()/redo() restore snapshots.
  // Because PieceTable snapshots are just the piece list (see
  // PieceTable::Snapshot), this is cheap regardless of document size. Undo
  // history is per-buffer, like vim, shared by every window viewing it.
  void begin_undo_group();
  void undo();
  void redo();

  // Search state persists across mode transitions and buffer switches (like
  // registers) so 'n' and 'N' can repeat the last '/' or '?' search, or the
  // last '*'/'#' word search, regardless of what's happened since.
  const std::string& last_search_pattern() const { return last_search_pattern_; }
  bool last_search_forward() const { return last_search_forward_; }
  void set_last_search(std::string pattern, bool forward) {
    last_search_pattern_ = std::move(pattern);
    last_search_forward_ = forward;
  }
  // Jumps to the next/previous match of the last search pattern. Returns
  // false (no-op) if there is no pattern set or it doesn't occur anywhere.
  bool jump_to_search(bool forward);

  // Find & replace (plain substring, no regex -- same scope as search).
  // If the cursor is currently sitting exactly at an occurrence of
  // `find`, replaces it and returns true; otherwise a no-op returning
  // false (callers pair this with jump_to_search to walk through
  // matches one at a time, "Replace" in a gedit-style dialog).
  bool replace_current_match(std::string_view find, std::string_view replace_with);
  // Replaces every non-overlapping occurrence of `find` in the whole
  // buffer as a single undoable action. Returns the number replaced.
  size_t replace_all(std::string_view find, std::string_view replace_with);

  // Sorts lines [start_line, end_line] (inclusive, clamped to the buffer)
  // lexicographically, replacing that range in place as a single
  // undoable action. Used by the Tools > Sort menu, over either the
  // current Visual selection's line range or the whole buffer.
  void sort_lines(size_t start_line, size_t end_line, bool reverse);

  // Multiple buffers (:e, :bn, :bp, :ls). Opening a path that's already
  // open just switches to it rather than duplicating it; opening a path
  // that doesn't exist on disk yet starts an empty buffer with that name,
  // matching vim's ":e newfile.txt". These act on the CURRENT WINDOW's
  // buffer assignment; other windows viewing a different buffer are
  // unaffected.
  size_t buffer_count() const { return buffers_.size(); }
  size_t current_buffer_index() const { return cur_window().buffer_index; }
  const std::string& buffer_filename(size_t index) const {
    return buffers_[index].filename;
  }
  bool buffer_dirty(size_t index) const { return buffers_[index].dirty; }
  void switch_to_buffer(size_t index);
  void next_buffer();
  void prev_buffer();
  void open_buffer(const std::string& path);
  // File > New: always adds a fresh, empty, unnamed buffer and shows it in
  // the current window. open_buffer("") can't do this -- it treats the empty
  // path as "the unnamed buffer", so while an unnamed buffer is open (the
  // default one at startup, usually holding whatever was just pasted into it)
  // it only switches back to that same buffer and File > New appears to do
  // nothing. The previous buffer, unsaved changes included, stays open.
  void new_buffer();
  // Closes the current window's buffer (:bd), same as File > Close File.
  // A no-op if the buffer is dirty -- matching ":q" (see ExCommandKind::
  // Quit's handling), which silently declines rather than prompting; this
  // editor doesn't model an unsaved-changes confirmation dialog anywhere,
  // so ":w" first is the only way to actually discard the buffer. Every
  // window viewing the closed buffer (not just this one -- other splits
  // could share it) moves to the next buffer in the list first, so no
  // window is ever left pointing at a buffer index that no longer exists.
  // If it's the last buffer, there's nothing to fall back to, so it's
  // reset to a fresh empty one in place instead -- matching "File > New"
  // -- since every Window/cur_buffer() call assumes at least one buffer
  // always exists.
  void close_buffer();
  // Same as close_buffer() but also closes a dirty buffer, discarding its
  // unsaved changes (:bd!). The frontend calls this only after the user has
  // confirmed the discard.
  void discard_buffer();

  // The current buffer's syntax highlighter (one per buffer, since
  // different open files can be different languages). Defaults to a
  // PlainHighlighter; callers that know the file type (e.g. Editor's own
  // open_file/open_buffer, by extension) can install a real one.
  Highlighter& highlighter() { return *cur_buffer().highlighter; }
  const Highlighter& highlighter() const { return *cur_buffer().highlighter; }
  void set_highlighter(std::unique_ptr<Highlighter> h) {
    cur_buffer().highlighter = std::move(h);
    cur_buffer().highlighter->set_text(buffer().to_string());
  }

  // Windows (:sp, :vsp, Ctrl-W). A window is a cursor position onto some
  // buffer; splitting duplicates the current window (same buffer, same
  // cursor) so both start out looking at the same place. Only one uniform
  // orientation is supported at a time -- the first split in a session
  // fixes it, and later splits (regardless of :sp vs :vsp) join that same
  // row/column rather than nesting into a general split tree. That's a
  // deliberate scope cut: it covers the common "N panes side by side" or
  // "N panes stacked" cases without the complexity of arbitrary nested
  // layouts.
  size_t window_count() const { return windows_.size(); }
  size_t current_window_index() const { return current_window_; }
  void set_current_window(size_t index) {
    if (index < windows_.size()) current_window_ = index;
  }
  SplitLayout split_layout() const { return split_layout_; }
  void split_horizontal();  // :sp -- stacked (top/bottom) panes
  void split_vertical();    // :vsp -- side-by-side (left/right) panes
  void next_window();       // Ctrl-W -- cycles focus
  void close_window();      // :close

  // Per-window vertical scroll position (top visible buffer line normally,
  // or top visible aligned visual row when the window is in compare mode).
  // Owned in core so synchronized scrolling can be driven and tested
  // without a GUI.
  size_t window_top_row(size_t window_index) const;
  void set_window_top_row(size_t window_index, size_t row);
  // Scrolls `window_index` by `delta` rows, clamped to [0, max_row]. When
  // synchronized scrolling is enabled and `window_index` is one of the two
  // compare panes, applies the same delta to the partner pane (clamped) in
  // one step so there is never a scroll feedback loop.
  void scroll_window_by(size_t window_index, std::ptrdiff_t delta, size_t max_row);
  // Adjusts `window_index`'s top_row so its cursor is within
  // [top_row, top_row + visible_rows), syncing the partner compare pane
  // when synchronized scrolling is active.
  void ensure_cursor_visible(size_t window_index, size_t visible_rows);
  // Maximum valid top_row for `window_index` (aligned rows - 1 in active
  // compare mode, or buffer line count - 1 otherwise).
  size_t window_max_top_row(size_t window_index) const;

  // Compare-files (:diff/:diffsplit <path>, :diffthis, :diffoff, :diffupdate).
  // Vertically splits and opens `path` alongside the current buffer,
  // computes a cached Myers aligned diff (with display-only filler rows
  // and hunk list), and enables synchronized scrolling between the two
  // compare panes. Recomputes on open, save, or explicit diff_update() --
  // not on every keystroke or frame.
  void diff_with(const std::string& path, const DiffOptions& options = {});
  void diff_this(const DiffOptions& options = {});
  void diff_off();
  void diff_update(const DiffOptions& options = {});
  bool is_diffing() const { return diff_session_.has_value(); }
  bool is_diff_window(size_t window_index) const;
  bool diff_window_is_left(size_t window_index) const;
  bool is_diff_stale() const;
  bool is_diff_timed_out() const;
  // Non-null while diffing and not timed out.
  const AlignedDiff* aligned_diff() const;
  // Synchronized scrolling between the two compare panes (on by default
  // when entering compare mode; toggleable via Tools > Synchronized
  // Scrolling, command palette, or :diffsync).
  bool diff_sync_scroll() const;
  void set_diff_sync_scroll(bool enabled);
  void toggle_diff_sync_scroll();
  // Hunk navigation (]c / [c in vi mode, Alt+Down / Alt+Up in gedit mode,
  // Tools > Next/Previous Change). Returns true if the cursor moved to a
  // hunk, false if there are no more changes in that direction (leaving
  // the cursor put and setting last_error to "no more changes").
  bool next_diff_hunk(int count = 1);
  bool prev_diff_hunk(int count = 1);
  // The cached diff status for each line of the buffer shown in window
  // `window_index`, or empty if that window isn't part of the active diff.
  std::vector<DiffLineStatus> diff_status_for_window(size_t window_index) const;

  // Git gutter markers: per-line status of the current buffer against
  // its content at the git HEAD commit (not the on-disk file -- an
  // unsaved edit shows as changed too, same as any live diff-as-you-type
  // gutter). The git HEAD content is fetched at most once per buffer
  // (git_head_fetched_ latches it, even on failure, so a file outside
  // any repo doesn't retry the subprocess call every frame); the diff
  // itself is still recomputed each call, same tradeoff as
  // diff_status_for_window. Only Added/Unchanged are meaningful here --
  // a line-based diff has no notion of "modified" separate from
  // "removed old + added new," so a changed line just reads as Added.
  const std::vector<DiffLineStatus>& git_diff_status();

  // Language server integration (currently: clangd for C++ files only).
  // Started lazily the first time a C++ file becomes current; silently
  // does nothing if clangd isn't installed. Call poll_lsp() once per
  // frame from the frontend to process incoming messages.
  bool lsp_running() const { return lsp_->running(); }
  void poll_lsp() { lsp_->poll(); }
  // Diagnostics for the current file, columns converted to bytes.
  std::vector<LspDiagnostic> diagnostics() const;
  // The cursor column as LSP counts it (UTF-16 code units).
  size_t lsp_cursor_col() const;
  // 'gd': jumps to the definition of the symbol under the cursor,
  // switching buffers if it's in a different file. No-op if clangd isn't
  // running or the request comes back empty.
  void go_to_definition();
  // 'K': asynchronously fetches hover text for the symbol under the
  // cursor; see hover_text() for the result once it arrives.
  void request_hover();
  const std::optional<std::string>& hover_text() const { return hover_text_; }
  void dismiss_hover() { hover_text_.reset(); }

  // Crash-recovery swap (see docs/crash-recovery.md). poll_recovery() flushes
  // debounced autosaves; pending_recovery() is set after open when a swap
  // offers unsaved text. Opening several such files (`ze -d a b`) queues one
  // offer each, oldest first; accept/discard answer the front one. The
  // frontend owns the Recover/Discard modal.
  std::optional<RecoveryOffer> pending_recovery() const {
    if (pending_recoveries_.empty()) return std::nullopt;
    return pending_recoveries_.front();
  }
  void accept_recovery();
  void discard_recovery();
  void poll_recovery();
  // Immediately writes swaps for any dirty named buffers with an armed debounce.
  void flush_recovery();


  // Options (set via a config script's zedit.set_option(), or the :lua
  // command). Deliberately just one field rather than a generic key-value
  // bag -- add more fields here as real options accumulate.
  int tabstop() const { return tabstop_; }
  void set_tabstop(int n) { tabstop_ = std::max(1, n); }
  void set_normal_remap(const std::unordered_map<char, std::string>& remap) {
    mode_sm_.set_normal_remap(remap);
  }

  // Enters Visual mode selecting the word under the cursor -- used by the
  // frontend's double-click handling (see ModeStateMachine::select_word_at_cursor).
  void select_word_at_cursor() { mode_sm_.select_word_at_cursor(*this); }

  // Enters Visual mode anchored at the current cursor -- used by the
  // frontend's mouse-drag selection (see ModeStateMachine::start_visual_selection).
  void start_visual_selection() { mode_sm_.start_visual_selection(*this); }

 private:
  void push_unnamed_to_clipboard() {
    if (!clipboard_.write || clipboard_push_suppressed_ || unnamed_register_.text.empty()) {
      return;
    }
    last_clipboard_text_ = unnamed_register_.text;
    clipboard_.write(last_clipboard_text_);
  }

  struct UndoEntry {
    PieceTable::Snapshot buffer_snapshot;
    Cursor cursor;
  };

  struct Buffer {
    PieceTable content;
    std::string filename;
    bool dirty = false;
    std::vector<UndoEntry> undo_stack;
    std::vector<UndoEntry> redo_stack;
    std::unique_ptr<Highlighter> highlighter = std::make_unique<PlainHighlighter>();
    // Where a window's cursor was the last time it looked at this buffer,
    // so switching back to it (via :e, :bn/:bp, or a tab click) returns
    // you to where you left off, matching vim.
    Cursor last_cursor;
    // Git gutter cache -- see git_diff_status(). git_head_fetched latches
    // true even when git_head_content ends up nullopt, so a file outside
    // any repo is only ever probed once, not every frame.
    std::optional<std::string> git_head_content;
    bool git_head_fetched = false;
    // HEAD split into lines once, and the last gutter result with the
    // content revision it was computed for (0 = none).
    std::vector<std::string> git_head_lines;
    std::vector<DiffLineStatus> git_diff_cache;
    uint64_t git_diff_revision = 0;
    // Absolute path used as the swap key (weakly_canonical when possible).
    std::string abs_path;
    // On-disk file identity and content hash at last successful load/save.
    Baseline disk_baseline;
    std::string disk_content_hash;
    // saved_at_ns of the swap file this buffer wrote (or accepted recovery from),
    // so :q!/:bd! only delete a swap that belongs to this buffer.
    int64_t owned_swap_saved_at_ns = 0;
    RecoveryDebouncer recovery_debounce;
  };

  struct Window {
    size_t buffer_index = 0;
    Cursor cursor;
    size_t top_row = 0;
  };

  struct DiffSession {
    size_t window_a = 0;
    size_t window_b = 1;
    size_t buffer_a = 0;
    size_t buffer_b = 1;
    uint64_t rev_a = 0;
    uint64_t rev_b = 0;
    AlignedDiff aligned;
    bool sync_scroll = true;
  };

  std::vector<Buffer> buffers_ = std::vector<Buffer>(1);
  std::vector<Window> windows_ = std::vector<Window>(1);
  size_t current_window_ = 0;
  SplitLayout split_layout_ = SplitLayout::Single;
  std::optional<DiffSession> diff_session_;
  ModeStateMachine mode_sm_;
  bool should_quit_ = false;
  bool quit_prompt_pending_ = false;
  bool save_conflict_pending_ = false;
  RegisterContent unnamed_register_;
  std::array<RegisterContent, 26> named_registers_;
  ClipboardBridge clipboard_;
  // What zedit last put on (or took from) the system clipboard, so a
  // paste can tell "someone else copied something" from "that's still
  // our own yank" without asking the clipboard for a MIME-level owner.
  std::string last_clipboard_text_;
  bool clipboard_push_suppressed_ = false;
  std::string last_search_pattern_;
  bool last_search_forward_ = true;
  // Boxed for the same reason JsonRpcTransport is boxed inside LspManager:
  // LspManager's own pending-request callbacks capture `this` (LspManager*),
  // so its address must never change even when Editor itself is moved (e.g.
  // Editor::open_file()'s return value being moved into App's member).
  std::unique_ptr<LspManager> lsp_ = std::make_unique<LspManager>();
  std::optional<std::string> hover_text_;
  int tabstop_ = 4;
  std::deque<RecoveryOffer> pending_recoveries_;

  Window& cur_window() { return windows_[current_window_]; }
  const Window& cur_window() const { return windows_[current_window_]; }
  Buffer& cur_buffer() { return buffers_[cur_window().buffer_index]; }
  const Buffer& cur_buffer() const { return buffers_[cur_window().buffer_index]; }
  void do_split(SplitLayout requested);
  void switch_window_to_buffer(size_t index);
  void recompute_diff(const DiffOptions& options, bool reset_scroll);
  size_t cursor_visual_row(size_t window_index) const;
  void maybe_start_lsp_for_current_buffer();
  void mark_dirty() {
    cur_buffer().dirty = true;
    std::string text = cur_buffer().content.to_string();
    cur_buffer().highlighter->set_text(text);
    if (lsp_->running() && is_cpp_filename(cur_buffer().filename)) {
      lsp_->change_document(cur_buffer().filename, std::move(text));
    }
    if (!cur_buffer().filename.empty()) {
      cur_buffer().recovery_debounce.arm();
    }
  }
  void refresh_abs_path_and_baseline();
  void maybe_queue_recovery();
  // The open buffer for the file `path` names, however it is spelled.
  std::optional<size_t> find_buffer(const std::string& path) const;
  bool changed_on_disk() const;
  void finish_save();
  void replace_buffer_text(std::string_view text);
  static void write_buffer_swap(Buffer& buf);
  static void discard_swap(Buffer& buf);
};

}  // namespace zedit::core

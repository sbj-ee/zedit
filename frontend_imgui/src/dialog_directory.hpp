#pragma once

#include <string>
#include <vector>

#include "zedit/core/editor.hpp"

namespace zedit::frontend {

// Where the Open, Save As and Compare With file dialogs start browsing.
// The dialogs are zedit's own ImGui directory browser on every platform
// (no native file panel), so this is the one place that decides.

// Picks the directory a file dialog starts in, in this order:
//   1. the directory of `buffer_path` (the current buffer's file), if the
//      buffer has a path and that directory still exists;
//   2. `last_opened_dir`, the directory of the last file opened this
//      session, if it is set and still exists;
//   3. `start_dir` (normally $HOME).
// A relative `buffer_path` is resolved against the current directory.
// The result is canonical when the chosen directory can be canonicalized.
std::string choose_dialog_directory(const std::string& buffer_path,
                                   const std::string& last_opened_dir,
                                   const std::string& start_dir);

// Session-only memory of the directory of the last file opened (or saved
// with Save As). Nothing is persisted. Feed it the paths of every open
// buffer once per frame with observe(); a named path that wasn't open on
// the previous call counts as newly opened, however it was opened (the
// Open dialog, a recent file, :e, Save As, or the command line).
class DialogDirectoryMemory {
 public:
  void observe(const std::vector<std::string>& open_paths);
  void observe(const zedit::core::Editor& ed);

  // Records `path`'s directory as the last opened one, if that directory
  // exists. Called by observe(); public for tests.
  void note_opened(const std::string& path);

  const std::string& last_opened_dir() const { return last_opened_dir_; }

 private:
  std::string last_opened_dir_;
  std::vector<std::string> previous_paths_;
};

// The process-wide session memory shared by the file dialogs.
DialogDirectoryMemory& dialog_directory_memory();

}  // namespace zedit::frontend

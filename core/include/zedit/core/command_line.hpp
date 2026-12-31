#pragma once

#include <string>
#include <string_view>

namespace zedit::core {

enum class ExCommandKind {
  Empty,
  Write,
  ForceWrite,
  Quit,
  WriteQuit,
  ForceWriteQuit,
  ForceQuit,
  Edit,
  NextBuffer,
  PrevBuffer,
  ListBuffers,
  CloseBuffer,
  ForceCloseBuffer,
  SplitHorizontal,
  SplitVertical,
  CloseWindow,
  Diff,
  DiffOff,
  DiffUpdate,
  DiffThis,
  DiffSync,
  Lua,
  GotoLine,
  Unknown,
};

struct ExCommand {
  ExCommandKind kind = ExCommandKind::Unknown;
  std::string argument;  // e.g. the path for :e or :diff, the code for :lua,
                          // the line number (as digits) for :N, or the
                          // whole command for Unknown
};

// Parses a hand-rolled subset of vim's Ex commands:
// :w :w! :q :wq :wq! :x :x! :q! :e <path> :bn :bp :ls :bd/:bdelete :bd!/:bdelete!
// :sp :vsp/:vs :close/:clo :diff/:diffsplit <path> :diffoff :diffupdate
// :diffthis :diffsync :lua <code> :N (goto line N)
ExCommand parse_ex_command(std::string_view input);

}  // namespace zedit::core

#pragma once

#include <string>
#include <string_view>

namespace zedit::frontend {

// The OS window title: "zedit <version> — <file name>", with " [+]"
// appended while the buffer has unsaved changes (the same marker the
// status line uses). `filename` is the buffer's path as the editor holds
// it; only its file name is shown. An empty `filename` (an unnamed
// buffer) shows "[No Name]", zedit's usual placeholder.
std::string format_window_title(std::string_view version, std::string_view filename, bool dirty);

}  // namespace zedit::frontend

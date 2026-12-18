#pragma once

#include <string>
#include <string_view>

namespace zedit::frontend {

struct CliArgs {
  bool diff_mode = false;
  std::string file_a;
  std::string file_b;
  std::string error;  // non-empty on invalid invocation (e.g. lone -d)
};

// Parses zedit's command line:
//   ze                    -> empty buffer
//   ze <file>             -> open <file>
//   ze -d <a> <b>         -> open <a> and <b> in side-by-side compare mode
//   ze --diff <a> <b>     -> same as -d
// A lone -d/--diff or missing second path is an error, not a blank window.
inline CliArgs parse_cli_args(int argc, const char* const* argv) {
  CliArgs out;
  if (argc < 2) {
    return out;
  }
  std::string_view arg1(argv[1]);
  if (arg1 == "-d" || arg1 == "--diff") {
    if (argc < 4) {
      out.error = "usage: ze -d <file1> <file2>";
      return out;
    }
    if (argc > 4) {
      out.error = "too many arguments for -d (usage: ze -d <file1> <file2>)";
      return out;
    }
    out.diff_mode = true;
    out.file_a = argv[2];
    out.file_b = argv[3];
    if (out.file_a.empty() || out.file_b.empty()) {
      out.error = "usage: ze -d <file1> <file2>";
    }
    return out;
  }
  out.file_a = std::string(arg1);
  return out;
}

}  // namespace zedit::frontend

#pragma once

#include <string>
#include <string_view>

namespace zedit::frontend {

enum class CliAction {
  Edit,         // open the editor (the default)
  ShowVersion,  // --version / -v: print the version and exit 0
  ShowHelp,     // --help / -h: print usage and exit 0
};

struct CliArgs {
  CliAction action = CliAction::Edit;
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
//   ze --version | -v     -> print the version and exit
//   ze --help | -h        -> print usage and exit
//   ze -- <file>          -> open <file>, even if its name starts with '-'
// A lone -d/--diff or missing second path is an error, not a blank window.
// Any other argument that starts with '-' (except a lone "-") is an
// unknown option and an error, so `ze --version` can never open a buffer
// named "--version" (it did before 1.13.2).
inline CliArgs parse_cli_args(int argc, const char* const* argv) {
  CliArgs out;
  if (argc < 2) {
    return out;
  }
  std::string_view arg1(argv[1]);
  if (arg1 == "--version" || arg1 == "-v") {
    out.action = CliAction::ShowVersion;
    return out;
  }
  if (arg1 == "--help" || arg1 == "-h") {
    out.action = CliAction::ShowHelp;
    return out;
  }
  if (arg1 == "--") {
    if (argc >= 3) {
      out.file_a = std::string(argv[2]);
    }
    return out;
  }
  if (arg1.size() > 1 && arg1.front() == '-' && arg1 != "-d" && arg1 != "--diff") {
    out.error = "unknown option: " + std::string(arg1);
    return out;
  }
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

// Usage text printed by --help and after an unknown option.
inline constexpr std::string_view kCliUsage =
    "usage: ze [options] [file]\n"
    "       ze -d <file1> <file2>\n"
    "\n"
    "options:\n"
    "  -d, --diff <file1> <file2>  compare two files side by side\n"
    "  -v, --version               print the version and exit\n"
    "  -h, --help                  print this help and exit\n"
    "  --                          treat the next argument as a file name\n";

}  // namespace zedit::frontend

// Command-line options: --version / --help print and exit without opening
// anything, unknown options fail, and -- allows a file named like an option
// (1.13.2).
#include <catch2/catch_test_macros.hpp>

#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "cli.hpp"
#include "zedit/core/editor.hpp"
#include "zedit/core/version.hpp"

using zedit::frontend::CliAction;
using zedit::frontend::parse_cli_args;
namespace fs = std::filesystem;

namespace {

struct RunResult {
  int exit_code = -1;
  std::string out;
  std::string err;
};

std::string slurp(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Runs the built ze with an isolated HOME and working directory, capturing
// stdout and stderr. Only used for invocations that exit before the GUI.
RunResult run_ze(const fs::path& dir, const std::vector<std::string>& args) {
  RunResult r;
  fs::path out = dir / "stdout.txt";
  fs::path err = dir / "stderr.txt";
  pid_t pid = fork();
  if (pid == 0) {
    if (chdir(dir.c_str()) != 0) _exit(126);
    setenv("HOME", dir.c_str(), 1);
    setenv("XDG_CONFIG_HOME", (dir / "config").c_str(), 1);
    setenv("XDG_CACHE_HOME", (dir / "cache").c_str(), 1);
    setenv("XDG_STATE_HOME", (dir / "state").c_str(), 1);
    unsetenv("ZEDIT_SWAP_DIR");
    if (!freopen(out.c_str(), "w", stdout)) _exit(126);
    if (!freopen(err.c_str(), "w", stderr)) _exit(126);
    std::vector<char*> argv;
    std::string exe = ZEDIT_ZE_BINARY;
    argv.push_back(exe.data());
    std::vector<std::string> copy = args;
    for (std::string& a : copy) argv.push_back(a.data());
    argv.push_back(nullptr);
    execv(exe.c_str(), argv.data());
    _exit(127);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  r.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  r.out = slurp(out);
  r.err = slurp(err);
  return r;
}

fs::path fresh_dir(const std::string& name) {
  fs::path dir = fs::temp_directory_path() / ("zedit_cli_" + name);
  fs::remove_all(dir);
  fs::create_directories(dir);
  return dir;
}

// True if anything was written anywhere under dir except the captured output.
bool left_files_behind(const fs::path& dir) {
  for (const auto& e : fs::recursive_directory_iterator(dir)) {
    std::string name = e.path().filename().string();
    if (name != "stdout.txt" && name != "stderr.txt") return true;
  }
  return false;
}

}  // namespace

TEST_CASE("CLI parser: --version, --help, unknown options and --", "[cli]") {
  {
    const char* argv[] = {"ze", "--version"};
    CHECK(parse_cli_args(2, argv).action == CliAction::ShowVersion);
    const char* argv2[] = {"ze", "-v"};
    CHECK(parse_cli_args(2, argv2).action == CliAction::ShowVersion);
  }
  {
    const char* argv[] = {"ze", "--help"};
    CHECK(parse_cli_args(2, argv).action == CliAction::ShowHelp);
    const char* argv2[] = {"ze", "-h"};
    CHECK(parse_cli_args(2, argv2).action == CliAction::ShowHelp);
  }
  {
    const char* argv[] = {"ze", "--frobnicate"};
    auto args = parse_cli_args(2, argv);
    CHECK(args.action == CliAction::Edit);
    CHECK(args.error == "unknown option: --frobnicate");
    CHECK(args.file_a.empty());
  }
  {
    const char* argv[] = {"ze", "--", "--version"};
    auto args = parse_cli_args(3, argv);
    CHECK(args.error.empty());
    CHECK(args.action == CliAction::Edit);
    CHECK(args.file_a == "--version");
  }
  {
    const char* argv[] = {"ze", "--"};
    auto args = parse_cli_args(2, argv);
    CHECK(args.error.empty());
    CHECK(args.file_a.empty());
  }
  {
    // A lone "-" is still a file name.
    const char* argv[] = {"ze", "-"};
    auto args = parse_cli_args(2, argv);
    CHECK(args.error.empty());
    CHECK(args.file_a == "-");
  }
}

TEST_CASE("ze --version and --help print and exit without creating files", "[cli]") {
  for (const char* flag : {"--version", "-v"}) {
    fs::path dir = fresh_dir(std::string("version") + (flag[1] == '-' ? "_long" : "_short"));
    RunResult r = run_ze(dir, {flag});
    CHECK(r.exit_code == 0);
    CHECK(r.out == std::string("zedit ") + zedit::core::version_string() + "\n");
    CHECK(r.err.empty());
    CHECK_FALSE(fs::exists(dir / "--version"));
    CHECK_FALSE(left_files_behind(dir));
  }
  for (const char* flag : {"--help", "-h"}) {
    fs::path dir = fresh_dir(std::string("help") + (flag[1] == '-' ? "_long" : "_short"));
    RunResult r = run_ze(dir, {flag});
    CHECK(r.exit_code == 0);
    CHECK(r.out.find("usage: ze") != std::string::npos);
    CHECK(r.out.find("--version") != std::string::npos);
    CHECK(r.err.empty());
    CHECK_FALSE(left_files_behind(dir));
  }
}

TEST_CASE("ze with an unknown option fails without opening anything", "[cli]") {
  fs::path dir = fresh_dir("unknown");
  RunResult r = run_ze(dir, {"--frobnicate"});
  CHECK(r.exit_code != 0);
  CHECK(r.exit_code > 0);
  CHECK(r.out.empty());
  CHECK(r.err.find("unknown option: --frobnicate") != std::string::npos);
  CHECK(r.err.find("usage: ze") != std::string::npos);
  CHECK_FALSE(fs::exists(dir / "--frobnicate"));
  CHECK_FALSE(left_files_behind(dir));
}

TEST_CASE("CLI parser: -- passes a literal --version through as the file", "[cli]") {
  const char* argv[] = {"ze", "--", "--help"};
  auto args = parse_cli_args(3, argv);
  CHECK(args.action == CliAction::Edit);
  CHECK(args.error.empty());
  CHECK(args.file_a == "--help");

  // And the editor opens that name rather than treating it as an option.
  fs::path dir = fresh_dir("dashdash");
  {
    std::ofstream(dir / "--version") << "literal\n";
  }
  zedit::core::Editor ed = zedit::core::Editor::open_file((dir / "--version").string());
  CHECK(fs::path(ed.filename()).filename() == "--version");
  CHECK(ed.buffer().to_string() == "literal\n");
}

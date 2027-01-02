#pragma once

#include <functional>
#include <string>
#include <vector>

namespace zedit::core::mac {

// macOS in-place update from a .dmg whose minisign signature and SHA-256 the
// caller has already verified. The flow is portable (commands go through a
// Runner), so it is unit-tested on Linux too.
inline constexpr const char* kBundleId = "io.github.sbj-ee.zedit";
inline constexpr const char* kAppName = "ze.app";

using Argv = std::vector<std::string>;

Argv attach_command(const std::string& dmg, const std::string& mount);
Argv detach_command(const std::string& mount, bool force = false);
Argv copy_command(const std::string& source, const std::string& dest);
Argv plist_command(const std::string& bundle);
Argv codesign_command(const std::string& bundle);
Argv system_version_command();

// "/Applications/ze.app" for "/Applications/ze.app/Contents/MacOS/ze"; empty otherwise.
std::string bundle_of(const std::string& executable);
// The running macOS executable; empty on other systems.
std::string current_executable();
// Why this bundle can't be replaced; empty when it can.
std::string location_problem(const std::string& bundle);

// Empty when the Info.plist JSON describes the offered, newer zedit.
std::string check_bundle_info(const std::string& json, const std::string& expected_version,
                              const std::string& current_version, const std::string& system_version);
// Empty when the installed bundle is zedit; fills *version with its version.
std::string check_installed_info(const std::string& json, std::string* version);

struct CommandResult {
  bool started = false;
  int exit_code = -1;
  std::string output;
  bool ok() const { return started && exit_code == 0; }
};
// Runs argv without a shell. stdin_file, when not empty, is the command's stdin.
using Runner = std::function<CommandResult(const Argv& argv, const std::string& stdin_file)>;

// Filesystem operations of the swap; return 0 or an errno value. Tests replace them.
struct SwapOps {
  std::function<int(const std::string&, const std::string&)> exchange;  // atomic exchange
  std::function<int(const std::string&, const std::string&)> rename;
};
SwapOps default_swap_ops();

enum class SwapMethod { None, Exchange, TwoStep };

struct SwapResult {
  bool installed = false;
  bool preserve_staging = false;  // staging holds the only copy of the previous app
  SwapMethod method = SwapMethod::None;
  std::string error;
};

// Which copy of the app staging holds decides what a failed update does.
enum class FailureAction {
  RemoveStaging,   // installed app is intact; discard the new copy
  Rollback,        // installed app is the new one; put the previous one back
  PreserveStaging  // staging holds the previous app and the install location is empty
};
FailureAction failure_action(const SwapResult& swap);

SwapResult swap_bundles(const std::string& installed, const std::string& staged,
                        const std::string& backup, const SwapOps& ops);
// Puts the previous app back after a successful swap. False: staging still holds it.
bool rollback_swap(const SwapResult& swap, const std::string& installed, const std::string& staged,
                   const std::string& backup, const SwapOps& ops);

struct Request {
  std::string dmg;
  std::string executable;
  std::string expected_version;
  std::string current_version;
  std::string temp_root;  // empty = $TMPDIR, else /tmp
};

struct Result {
  bool installed = false;
  std::string executable;  // the new app's executable, for Restart Now
  std::string error;
  std::string preserved_backup;  // previous app, when rollback failed
};

Result install(const Request& request, const Runner& run, const SwapOps& ops = default_swap_ops());

}  // namespace zedit::core::mac

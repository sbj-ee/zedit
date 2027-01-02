#include "zedit/core/mac_update.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <thread>
#include <utility>

#include <nlohmann/json.hpp>

#include "zedit/core/update.hpp"

#if defined(__APPLE__)
#include <cstdint>
#include <mach-o/dyld.h>
#include <sys/stdio.h>
#endif

namespace zedit::core::mac {

namespace fs = std::filesystem;

Argv attach_command(const std::string& dmg, const std::string& mount) {
  return {"/usr/bin/hdiutil", "attach", "-nobrowse", "-readonly", "-noautoopen", "-mountpoint",
          mount, dmg};
}
Argv detach_command(const std::string& mount, bool force) {
  if (force) return {"/usr/bin/hdiutil", "detach", mount, "-force", "-quiet"};
  return {"/usr/bin/hdiutil", "detach", mount, "-quiet"};
}
Argv copy_command(const std::string& source, const std::string& dest) {
  return {"/usr/bin/ditto", source, dest};
}
Argv plist_command(const std::string& bundle) {
  return {"/usr/bin/plutil", "-convert", "json", "-o", "-",
          (fs::path(bundle) / "Contents" / "Info.plist").string()};
}
Argv codesign_command(const std::string& bundle) {
  return {"/usr/bin/codesign", "--verify", "--deep", "--strict", bundle};
}
Argv system_version_command() { return {"/usr/bin/sw_vers", "-productVersion"}; }

namespace {

constexpr char kNewline = '\n';

std::string trim(std::string s) {
  const auto space = [](char c) { return c == kNewline || c == '\r' || c == ' ' || c == '\t'; };
  while (!s.empty() && space(s.back())) s.pop_back();
  size_t i = 0;
  while (i < s.size() && space(s[i])) ++i;
  return s.substr(i);
}

bool real_dir(const fs::path& p) {
  struct stat st {};
  return ::lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool exists_no_follow(const fs::path& p) {
  struct stat st {};
  return ::lstat(p.c_str(), &st) == 0;
}

std::string errstr(int code) { return std::strerror(code); }

std::string field(const nlohmann::json& o, const char* key) {
  auto it = o.find(key);
  return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

nlohmann::json parse_info(const std::string& json) {
  return nlohmann::json::parse(json, nullptr, false);
}

std::string make_private_dir(const fs::path& root, const std::string& prefix) {
  std::string templ = (root / (prefix + "XXXXXX")).string();
  std::vector<char> buf(templ.begin(), templ.end());
  buf.push_back('\0');
  if (::mkdtemp(buf.data()) == nullptr) return {};
  ::chmod(buf.data(), 0700);
  return std::string(buf.data());
}

void remove_tree(const std::string& dir) noexcept {
  if (dir.empty()) return;
  try {
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (!ec) return;
    // A bundle copied from a read-only image may have read-only directories.
    ::chmod(dir.c_str(), 0700);
    fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (real_dir(it->path())) ::chmod(it->path().c_str(), 0700);
    }
    ec.clear();
    fs::remove_all(dir, ec);
  } catch (...) {
  }
}

std::string failure(const std::string& what, const CommandResult& r) {
  std::string tail = trim(r.output);
  if (tail.size() > 400) tail = tail.substr(tail.size() - 400);
  return what + (tail.empty() ? "." : ": " + tail);
}

int plain_rename(const std::string& from, const std::string& to) {
  return std::rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
}

int native_exchange(const std::string& a, const std::string& b) {
#if defined(__APPLE__)
  return ::renamex_np(a.c_str(), b.c_str(), RENAME_SWAP) == 0 ? 0 : errno;
#else
  (void)a;
  (void)b;
  return ENOTSUP;
#endif
}

bool unsupported(int code) {
  return code == ENOTSUP || code == EOPNOTSUPP || code == EINVAL;
}

}  // namespace

std::string bundle_of(const std::string& executable) {
  if (executable.empty()) return {};
  fs::path exe(executable);
  if (!exe.is_absolute()) return {};
  const fs::path macos = exe.parent_path();
  const fs::path contents = macos.parent_path();
  const fs::path bundle = contents.parent_path();
  if (macos.filename() != "MacOS" || contents.filename() != "Contents") return {};
  const std::string name = bundle.filename().string();
  if (name.size() <= 4 || bundle.extension() != ".app") return {};
  return bundle.string();
}

std::string current_executable() {
#if defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> buf(static_cast<size_t>(size) + 1, '\0');
  if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
  std::string path(buf.data());
  // Keep a translocated path visible so it is refused below.
  if (path.find("/AppTranslocation/") != std::string::npos) return path;
  std::error_code ec;
  fs::path absolute = fs::absolute(path, ec);
  if (ec) return path;
  path = absolute.lexically_normal().string();
  const std::string bundle = bundle_of(path);
  struct stat st {};
  if (!bundle.empty() && ::lstat(bundle.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) return path;
  char* resolved = ::realpath(path.c_str(), nullptr);
  if (resolved == nullptr) return path;
  std::string out(resolved);
  std::free(resolved);
  return out;
#else
  return {};
#endif
}

std::string location_problem(const std::string& bundle) {
  if (bundle.empty() || !exists_no_follow(bundle)) {
    return "This zedit is not running from an app bundle.";
  }
  // macOS runs some downloaded, quarantined apps from a temporary read-only
  // copy (App Translocation). Don't move or modify that copy, and leave the
  // quarantine attributes as they are.
  if (bundle.find("/AppTranslocation/") != std::string::npos || bundle.rfind("/Volumes/", 0) == 0) {
    return "zedit is running from a disk image or a temporary copy. Drag it to Applications first.";
  }
  struct stat st {};
  if (::lstat(bundle.c_str(), &st) != 0) return "Couldn't read " + bundle + ".";
  if (S_ISLNK(st.st_mode)) return bundle + " is a link to another place.";
  if (!S_ISDIR(st.st_mode)) return "This zedit is not running from an app bundle.";
  const fs::path parent = fs::path(bundle).parent_path();
  if (::access(bundle.c_str(), W_OK | X_OK) != 0 || ::access(parent.c_str(), W_OK | X_OK) != 0) {
    return "You don't have permission to change " + bundle + ".";
  }
  return {};
}

std::string check_installed_info(const std::string& json, std::string* version) {
  const auto o = parse_info(json);
  if (!o.is_object()) return "Couldn't read the installed app's Info.plist.";
  if (field(o, "CFBundleIdentifier") != kBundleId) {
    return "The installed app's bundle identifier is not zedit's.";
  }
  const std::string v = field(o, "CFBundleShortVersionString");
  if (!SemVer::parse(v).valid) return "The installed app has no valid version.";
  if (version != nullptr) *version = v;
  return {};
}

std::string check_bundle_info(const std::string& json, const std::string& expected_version,
                              const std::string& current_version, const std::string& system_version) {
  const auto o = parse_info(json);
  if (!o.is_object()) return "Couldn't read the disk image app's Info.plist.";
  if (field(o, "CFBundleIdentifier") != kBundleId) return "The disk image doesn't contain zedit.";
  const std::string exe = field(o, "CFBundleExecutable");
  if (exe != "ze") return "The disk image doesn't contain zedit's executable.";
  const std::string found = field(o, "CFBundleShortVersionString");
  const SemVer v = SemVer::parse(found);
  const SemVer expected = SemVer::parse(expected_version);
  if (!v.valid) return "The disk image contains zedit with no valid version.";
  if (!expected.valid || SemVer::compare(v, expected) != 0) {
    return "The disk image contains zedit " + found + ", not " + expected_version + ".";
  }
  if (!is_newer_version(found, current_version)) {
    return "The disk image contains zedit " + found + ", which is not newer than " + current_version + ".";
  }
  const std::string minimum = field(o, "LSMinimumSystemVersion");
  if (!minimum.empty()) {
    const SemVer min = SemVer::parse(minimum);
    const SemVer sys = SemVer::parse(system_version);
    if (!min.valid || !sys.valid) return "Couldn't check which macOS version the update needs.";
    if (SemVer::compare(min, sys) > 0) return "zedit " + found + " needs macOS " + minimum + " or later.";
  }
  return {};
}

SwapOps default_swap_ops() { return {native_exchange, plain_rename}; }

FailureAction failure_action(const SwapResult& swap) {
  if (swap.preserve_staging) return FailureAction::PreserveStaging;
  if (swap.installed) return FailureAction::Rollback;
  return FailureAction::RemoveStaging;
}

SwapResult swap_bundles(const std::string& installed, const std::string& staged,
                        const std::string& backup, const SwapOps& ops) {
  SwapResult r;
  const auto fail = [&](int code) {
    r.error = "Couldn't replace " + installed + ": " + errstr(code) + ".";
    return r;
  };
  // One atomic step: there is always a complete app in place. Not every file
  // system supports exchanging two directories.
  const int exchanged = ops.exchange(staged, installed);
  if (exchanged == 0) {
    r.installed = true;
    r.method = SwapMethod::Exchange;
    return r;
  }
  if (!unsupported(exchanged)) return fail(exchanged);

  const int moved = ops.rename(installed, backup);
  if (moved != 0) return fail(moved);
  const int placed = ops.rename(staged, installed);
  if (placed == 0) {
    r.installed = true;
    r.method = SwapMethod::TwoStep;
    return r;
  }
  const int restored = ops.rename(backup, installed);
  if (restored != 0) {
    r.preserve_staging = true;  // never delete the only copy left
    r.error = "Couldn't replace " + installed + ": " + errstr(placed) +
              ". The previous app couldn't be put back (" + errstr(restored) + "); it is at " +
              backup + ".";
    return r;
  }
  return fail(placed);
}

bool rollback_swap(const SwapResult& swap, const std::string& installed, const std::string& staged,
                   const std::string& backup, const SwapOps& ops) {
  if (!swap.installed) return false;
  if (swap.method == SwapMethod::Exchange) return ops.exchange(staged, installed) == 0;
  if (swap.method == SwapMethod::TwoStep) {
    if (ops.rename(installed, staged) != 0) return false;
    if (ops.rename(backup, installed) == 0) return true;
    // Keep a working app in place if the previous one can't go back.
    (void)ops.rename(staged, installed);
    return false;
  }
  return false;
}

namespace {

struct Cleanup {
  Runner const* run = nullptr;
  std::string mount_root;
  std::string mount;
  std::string staging;
  bool mounted = false;
  bool preserve = false;
  int lock_fd = -1;

  bool detach() {
    if (!mounted) return true;
    try {
      CommandResult r = (*run)(detach_command(mount), "");
      if (!r.ok()) {
        for (int i = 0; i < 2 && !r.ok(); ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(200));
          r = (*run)(detach_command(mount), "");
        }
      }
      if (!r.ok()) r = (*run)(detach_command(mount, true), "");
      if (r.ok()) mounted = false;
    } catch (...) {
    }
    return !mounted;
  }

  void finish() noexcept {
    const bool detached = mounted ? detach() : true;
    if (detached) {
      if (!mount.empty()) ::rmdir(mount.c_str());
      if (!mount_root.empty()) {
        const std::string input = (fs::path(mount_root) / "input").string();
        ::unlink(input.c_str());
        ::rmdir(mount_root.c_str());
      }
    }
    // Still mounted: leave the private mount folder alone.
    mount.clear();
    mount_root.clear();
    if (!preserve) remove_tree(staging);
    staging.clear();
    if (lock_fd >= 0) {
      ::close(lock_fd);
      lock_fd = -1;
    }
  }

  ~Cleanup() { finish(); }
};

void remove_stale_staging(const fs::path& parent) {
  std::error_code ec;
  std::vector<std::string> stale;
  for (fs::directory_iterator it(parent, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (name.rfind(".zedit-update-", 0) != 0) continue;
    struct stat st {};
    if (::lstat(it->path().c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::getuid()) continue;
    const auto age = fs::file_time_type::clock::now() - fs::last_write_time(it->path(), ec);
    if (ec) {
      ec.clear();
      continue;
    }
    if (age > std::chrono::hours(24)) stale.push_back(it->path().string());
  }
  for (const auto& s : stale) remove_tree(s);
}

bool executable_file(const std::string& bundle) {
  struct stat st {};
  const fs::path exe = fs::path(bundle) / "Contents" / "MacOS" / "ze";
  return real_dir(bundle) && real_dir(fs::path(bundle) / "Contents") &&
         real_dir(fs::path(bundle) / "Contents" / "MacOS") &&
         ::lstat(exe.c_str(), &st) == 0 && S_ISREG(st.st_mode) && ::access(exe.c_str(), X_OK) == 0;
}

bool is_mount_point(const std::string& mount) {
  struct stat a {};
  struct stat b {};
  if (mount.empty()) return false;
  const fs::path parent = fs::path(mount).parent_path();
  return ::lstat(mount.c_str(), &a) == 0 && ::lstat(parent.c_str(), &b) == 0 && a.st_dev != b.st_dev;
}

}  // namespace

Result install(const Request& req, const Runner& run, const SwapOps& ops) {
  Result result;
  Cleanup c;
  c.run = &run;
  try {
    const std::string installed = bundle_of(req.executable);
    const auto fail = [&](std::string why) {
      result.installed = false;
      result.error = std::move(why);
      if (c.preserve && result.preserved_backup.empty()) result.preserved_backup = c.staging;
      c.finish();
      return result;
    };
    if (std::string why = location_problem(installed); !why.empty()) return fail(why);
    const fs::path parent = fs::path(installed).parent_path();

    // Serialize updates from several running copies of zedit.
    c.lock_fd = ::open(parent.c_str(), O_RDONLY | O_CLOEXEC);
    if (c.lock_fd < 0) return fail("Couldn't open " + parent.string() + ": " + errstr(errno) + ".");
    if (::flock(c.lock_fd, LOCK_EX | LOCK_NB) != 0) {
      if (errno == EWOULDBLOCK || errno == EAGAIN) {
        return fail("Another copy of zedit is installing an update.");
      }
      // Locking isn't supported everywhere; the swap itself is still safe.
    }

    CommandResult r = run(plist_command(installed), "");
    if (!r.ok()) return fail(failure("Couldn't read the installed app's Info.plist", r));
    std::string installed_version;
    if (std::string why = check_installed_info(r.output, &installed_version); !why.empty()) {
      return fail(why);
    }

    fs::path temp = req.temp_root;
    if (temp.empty()) {
      const char* tmp = std::getenv("TMPDIR");
      temp = (tmp != nullptr && *tmp != '\0') ? tmp : "/tmp";
    }
    // Same volume as the installed app, so the swap is a rename.
    c.staging = make_private_dir(parent, ".zedit-update-");
    if (c.staging.empty()) {
      return fail("Couldn't create a folder in " + parent.string() + ": " + errstr(errno) + ".");
    }
    c.mount_root = make_private_dir(temp, "zedit-mount-");
    if (c.mount_root.empty()) return fail("Couldn't create a private folder for the disk image.");
    c.mount = (fs::path(c.mount_root) / "image").string();
    if (::mkdir(c.mount.c_str(), 0700) != 0) {
      return fail("Couldn't create a private folder for the disk image.");
    }

    // Some CPack versions add the (MIT) license agreement to the DMG, and
    // hdiutil then asks to accept it. Choosing Install accepts that same license.
    const std::string input = (fs::path(c.mount_root) / "input").string();
    {
      std::ofstream in(input, std::ios::binary | std::ios::trunc);
      for (int i = 0; i < 8; ++i) in << 'Y' << kNewline;
      in.close();
      if (!in) return fail("Couldn't prepare the disk image input.");
    }

    std::string last_attach;
    for (int attempt = 0; attempt < 3; ++attempt) {
      r = run(attach_command(req.dmg, c.mount), input);
      if (r.ok()) {
        c.mounted = true;
        break;
      }
      last_attach = failure("Couldn't mount the disk image", r);
      if (is_mount_point(c.mount)) {
        c.mounted = true;
        return fail(last_attach);
      }
      if (!r.started) break;
      // hdiutil occasionally reports that a resource is temporarily unavailable.
      if (r.output.find("temporarily unavailable") == std::string::npos) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    if (!c.mounted) return fail(last_attach);

    std::string system_version;
    const auto read_and_check = [&](const std::string& bundle) -> std::string {
      if (!executable_file(bundle)) return "The disk image doesn't contain zedit (" + bundle + ").";
      CommandResult p = run(plist_command(bundle), "");
      if (!p.ok()) return failure("Couldn't read the app's Info.plist", p);
      const auto o = parse_info(p.output);
      if (o.is_object() && !field(o, "LSMinimumSystemVersion").empty() && system_version.empty()) {
        CommandResult s = run(system_version_command(), "");
        if (!s.ok()) return failure("Couldn't read the macOS version", s);
        system_version = trim(s.output);
      }
      std::string why = check_bundle_info(p.output, req.expected_version, req.current_version, system_version);
      if (!why.empty()) return why;
      // Another instance may already have installed this or a newer version.
      return check_bundle_info(p.output, req.expected_version, installed_version, system_version);
    };

    const std::string source = (fs::path(c.mount) / kAppName).string();
    if (std::string why = read_and_check(source); !why.empty()) return fail(why);

    // ditto keeps symlinks, permissions, extended attributes and the code signature.
    const std::string staged = (fs::path(c.staging) / kAppName).string();
    const std::string backup = (fs::path(c.staging) / "previous.app").string();
    r = run(copy_command(source, staged), "");
    if (!r.ok()) return fail(failure("Couldn't copy the new app next to the installed one", r));

    // From here on only the copy counts: it is what gets installed.
    if (std::string why = read_and_check(staged); !why.empty()) return fail(why);
    r = run(codesign_command(staged), "");
    if (!r.ok()) return fail(failure("The new app's code signature is not valid", r));

    if (!c.detach()) return fail("Couldn't detach the disk image.");

    // Recheck the installed app right before replacing it.
    r = run(plist_command(installed), "");
    if (!r.ok()) return fail(failure("Couldn't read the installed app's Info.plist", r));
    if (std::string why = check_installed_info(r.output, &installed_version); !why.empty()) {
      return fail(why);
    }
    r = run(plist_command(staged), "");
    if (!r.ok()) return fail(failure("Couldn't read the app's Info.plist", r));
    if (std::string why = check_bundle_info(r.output, req.expected_version, installed_version,
                                            system_version);
        !why.empty()) {
      return fail(why);
    }
    if (std::string why = location_problem(installed); !why.empty()) return fail(why);

    SwapResult swap = swap_bundles(installed, staged, backup, ops);
    if (!swap.installed) {
      c.preserve = failure_action(swap) == FailureAction::PreserveStaging;
      if (c.preserve) result.preserved_backup = backup;
      return fail(swap.error);
    }

    std::string after;
    try {
      after = read_and_check(installed);
    } catch (const std::exception& e) {
      after = e.what();
    }
    if (!after.empty()) {
      if (failure_action(swap) == FailureAction::Rollback &&
          rollback_swap(swap, installed, staged, backup, ops)) {
        return fail("The installed update failed its final check, so the previous version was restored. " +
                    after);
      }
      c.preserve = true;
      result.preserved_backup = swap.method == SwapMethod::Exchange ? staged : backup;
      return fail("The installed update failed its final check: " + after +
                  " The previous app is at " + result.preserved_backup + ".");
    }

    result.installed = true;
    result.executable = (fs::path(installed) / "Contents" / "MacOS" / "ze").string();
    // The new app is verified and in place; remove the previous copy now.
    const std::string finished_staging = c.staging;
    remove_tree(finished_staging);
    c.staging.clear();
    // Copies left by a crash or forced quit during an earlier update.
    remove_stale_staging(parent);
    c.finish();
    return result;
  } catch (const std::exception& e) {
    if (!result.installed) {
      result.error = std::string("The macOS update failed: ") + e.what();
    }
  }
  c.finish();
  return result;
}

}  // namespace zedit::core::mac

// macOS in-place update logic. Most tests use a stand-in for the macOS
// commands, so they run on Linux and macOS; the macOS-only test at the end
// uses a real disk image and a temporary app bundle.
#include <catch2/catch_test_macros.hpp>

#include <sys/file.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "zedit/core/mac_update.hpp"

using namespace zedit::core;
namespace fs = std::filesystem;

namespace {

std::string slurp(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

nlohmann::json info(const std::string& version, const std::string& id = mac::kBundleId) {
  return {{"CFBundleIdentifier", id},
          {"CFBundleShortVersionString", version},
          {"CFBundleExecutable", "ze"}};
}

void make_app(const fs::path& app, const nlohmann::json& plist) {
  fs::create_directories(app / "Contents" / "MacOS");
  fs::create_directories(app / "Contents" / "Resources");
  std::ofstream(app / "Contents" / "Info.plist") << plist.dump();
  const fs::path exe = app / "Contents" / "MacOS" / "ze";
  std::ofstream(exe) << plist.value("CFBundleShortVersionString", std::string("unknown"));
  fs::permissions(exe, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec,
                  fs::perm_options::replace);
  std::ofstream(app / "Contents" / "Resources" / "data") << "resource";
}

size_t count_entries(const fs::path& dir) {
  size_t n = 0;
  for (auto it = fs::directory_iterator(dir); it != fs::directory_iterator(); ++it) ++n;
  return n;
}

void copy_tree(const fs::path& from, const fs::path& to) {
  fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks);
}

int rename_op(const std::string& a, const std::string& b) {
  return std::rename(a.c_str(), b.c_str()) == 0 ? 0 : errno;
}

// Simulates macOS RENAME_SWAP for tests on any system.
int exchange_op(const std::string& a, const std::string& b) {
  const std::string tmp = a + ".exchange";
  int e = rename_op(a, tmp);
  if (e != 0) return e;
  e = rename_op(b, a);
  if (e != 0) return e;
  return rename_op(tmp, b);
}

struct MacFixture {
  fs::path root, apps, temp, image, app, dmg;
  nlohmann::json offered = info("1.8.0");
  std::vector<mac::Argv> calls;
  std::string license_input;
  bool mounted = false;
  bool missing_app = false;
  bool symlink_app = false;
  bool private_mount = false;
  std::string fail_step;  // attach, copy, codesign, detach, detach-all
  std::function<void()> after_copy;

  MacFixture() {
    char templ[] = "/tmp/zedit-mac-test-XXXXXX";
    root = fs::path(::mkdtemp(templ));
    root = fs::canonical(root);
    apps = root / "Applications folder";
    temp = root / "tmp";
    image = root / "image contents";
    fs::create_directories(apps);
    fs::create_directories(temp);
    fs::create_directories(image);
    app = apps / "ze.app";
    dmg = root / "zedit-1.8.0-Darwin.dmg";
    std::ofstream(dmg) << "disk image";
    make_app(app, info("1.7.4"));
  }

  MacFixture(const MacFixture&) = delete;
  MacFixture& operator=(const MacFixture&) = delete;

  ~MacFixture() {
    std::error_code ec;
    fs::permissions(apps, fs::perms::owner_all, fs::perm_options::add, ec);
    fs::remove_all(root, ec);
  }

  mac::CommandResult run(const mac::Argv& argv, const std::string& input) {
    calls.push_back(argv);
    mac::CommandResult ok{true, 0, ""};
    mac::CommandResult bad{true, 1, "simulated failure"};
    const std::string& exe = argv.at(0);
    if (exe == "/usr/bin/hdiutil" && argv.at(1) == "attach") {
      license_input = slurp(input);
      if (fail_step == "attach") return bad;
      const fs::path mount = argv.at(argv.size() - 2);
      struct stat st {};
      private_mount = ::stat(mount.c_str(), &st) == 0 && (st.st_mode & 0777) == 0700;
      mounted = true;
      if (symlink_app) {
        make_app(image / "ze.app", offered);
        fs::create_directory_symlink(image / "ze.app", mount / "ze.app");
      } else if (!missing_app) {
        make_app(mount / "ze.app", offered);
      }
      return ok;
    }
    if (exe == "/usr/bin/hdiutil" && argv.at(1) == "detach") {
      const bool force = argv.size() > 3 && argv.at(3) == "-force";
      if (fail_step == "detach-all" || (fail_step == "detach" && !force)) return bad;
      const fs::path mount = argv.at(2);
      // Simulate unmounting: remove the contents, keep the mount point.
      for (const auto& e : fs::directory_iterator(mount)) fs::remove_all(e.path());
      mounted = false;
      return ok;
    }
    if (exe == "/usr/bin/ditto") {
      copy_tree(argv.at(1), argv.at(2));
      if (after_copy) after_copy();
      if (fail_step == "copy") return bad;
      return ok;
    }
    if (exe == "/usr/bin/plutil") {
      const fs::path p = argv.back();
      if (!fs::exists(p)) return bad;
      ok.output = slurp(p);
      return ok;
    }
    if (exe == "/usr/bin/codesign") return fail_step == "codesign" ? bad : ok;
    if (exe == "/usr/bin/sw_vers") {
      ok.output = std::string("14.5") + '\n';
      return ok;
    }
    return bad;
  }

  mac::Runner runner() {
    return [this](const mac::Argv& argv, const std::string& input) { return run(argv, input); };
  }

  mac::Request request() const {
    mac::Request r;
    r.dmg = dmg.string();
    r.executable = (app / "Contents" / "MacOS" / "ze").string();
    r.expected_version = "1.8.0";
    r.current_version = "1.7.4";
    r.temp_root = temp.string();
    return r;
  }

  mac::Result install(const mac::SwapOps& ops = {exchange_op, rename_op}) {
    return mac::install(request(), runner(), ops);
  }

  std::string installed_version() const { return slurp(app / "Contents" / "MacOS" / "ze"); }

  bool ran(const std::string& exe) const {
    for (const auto& c : calls)
      if (c.front() == exe) return true;
    return false;
  }

  void require_clean() const {
    CHECK_FALSE(mounted);
    CHECK(count_entries(temp) == 0);
    CHECK(count_entries(apps) == 1);
  }
};

}  // namespace

TEST_CASE("mac: command arguments keep paths as single arguments", "[mac-update]") {
  const std::string dmg = "/tmp/a folder/zedit; $(echo x).dmg";
  const std::string mount = "/tmp/private mount";
  REQUIRE(mac::attach_command(dmg, mount) ==
          mac::Argv{"/usr/bin/hdiutil", "attach", "-nobrowse", "-readonly", "-noautoopen",
                    "-mountpoint", mount, dmg});
  REQUIRE(mac::detach_command(mount) == mac::Argv{"/usr/bin/hdiutil", "detach", mount, "-quiet"});
  REQUIRE(mac::detach_command(mount, true) ==
          mac::Argv{"/usr/bin/hdiutil", "detach", mount, "-force", "-quiet"});
  REQUIRE(mac::copy_command("/m/ze.app", "/Applications/x/ze.app") ==
          mac::Argv{"/usr/bin/ditto", "/m/ze.app", "/Applications/x/ze.app"});
  REQUIRE(mac::plist_command("/Applications/ze.app") ==
          mac::Argv{"/usr/bin/plutil", "-convert", "json", "-o", "-",
                    "/Applications/ze.app/Contents/Info.plist"});
  REQUIRE(mac::codesign_command("/Applications/ze.app") ==
          mac::Argv{"/usr/bin/codesign", "--verify", "--deep", "--strict", "/Applications/ze.app"});
  REQUIRE(mac::system_version_command() == mac::Argv{"/usr/bin/sw_vers", "-productVersion"});
}

TEST_CASE("mac: finds the app bundle of an executable", "[mac-update]") {
  REQUIRE(mac::bundle_of("/Applications/ze.app/Contents/MacOS/ze") == "/Applications/ze.app");
  REQUIRE(mac::bundle_of("/Applications/My Editor.app/Contents/MacOS/ze") ==
          "/Applications/My Editor.app");
  REQUIRE(mac::bundle_of("").empty());
  REQUIRE(mac::bundle_of("/usr/local/bin/ze").empty());
  REQUIRE(mac::bundle_of("/build/frontend_imgui/ze").empty());
  REQUIRE(mac::bundle_of("ze.app/Contents/MacOS/ze").empty());
  REQUIRE(mac::bundle_of("/Applications/.app/Contents/MacOS/ze").empty());
  REQUIRE(mac::bundle_of("/Applications/ze/Contents/MacOS/ze").empty());
}

TEST_CASE("mac: bundle information must name zedit and the offered newer version", "[mac-update]") {
  const auto check = [](const nlohmann::json& j, const std::string& expected = "1.8.0",
                        const std::string& current = "1.7.4", const std::string& sys = "14.5") {
    return mac::check_bundle_info(j.dump(), expected, current, sys);
  };
  REQUIRE(check(info("1.8.0")).empty());
  REQUIRE(check(info("1.10.0"), "1.10.0", "1.9.9").empty());

  SECTION("wrong bundle identifier") {
    REQUIRE_FALSE(check(info("1.8.0", "com.example.other")).empty());
    REQUIRE_FALSE(check(info("1.8.0", "")).empty());
    auto j = info("1.8.0");
    j.erase("CFBundleIdentifier");
    REQUIRE_FALSE(check(j).empty());
    j["CFBundleIdentifier"] = 42;
    REQUIRE_FALSE(check(j).empty());
  }
  SECTION("wrong executable") {
    auto j = info("1.8.0");
    j["CFBundleExecutable"] = "../../other";
    REQUIRE_FALSE(check(j).empty());
  }
  SECTION("same version or downgrade") {
    REQUIRE_FALSE(check(info("1.7.4"), "1.7.4", "1.7.4").empty());
    REQUIRE_FALSE(check(info("1.7.3"), "1.7.3", "1.7.4").empty());
  }
  SECTION("not the offered release") {
    REQUIRE_FALSE(check(info("1.9.0")).empty());
    REQUIRE_FALSE(check(info("1.8.0"), "invalid").empty());
    REQUIRE_FALSE(check(info("1.8.0"), "1.8.0", "invalid").empty());
  }
  SECTION("missing or invalid version") {
    REQUIRE_FALSE(check(info("")).empty());
    REQUIRE_FALSE(check(info("banana")).empty());
  }
  SECTION("minimum macOS version") {
    auto j = info("1.8.0");
    j["LSMinimumSystemVersion"] = "14.0";
    REQUIRE(check(j, "1.8.0", "1.7.4", "14.0").empty());
    REQUIRE(check(j, "1.8.0", "1.7.4", "15.1").empty());
    REQUIRE_FALSE(check(j, "1.8.0", "1.7.4", "13.6").empty());
    REQUIRE_FALSE(check(j, "1.8.0", "1.7.4", "").empty());
  }
  SECTION("unreadable plist") {
    REQUIRE_FALSE(mac::check_bundle_info("not json", "1.8.0", "1.7.4", "14.5").empty());
    REQUIRE_FALSE(mac::check_bundle_info("[]", "1.8.0", "1.7.4", "14.5").empty());
  }
  SECTION("installed app") {
    std::string v;
    REQUIRE(mac::check_installed_info(info("1.7.4").dump(), &v).empty());
    REQUIRE(v == "1.7.4");
    REQUIRE_FALSE(mac::check_installed_info(info("1.7.4", "com.example.other").dump(), &v).empty());
    REQUIRE_FALSE(mac::check_installed_info(info("").dump(), &v).empty());
  }
}

TEST_CASE("mac: replaces the installed app and removes temporary files", "[mac-update]") {
  MacFixture f;
  f.offered["LSMinimumSystemVersion"] = "11.0";
  SECTION("atomic exchange") {
    const mac::Result r = f.install();
    INFO(r.error);
    REQUIRE(r.installed);
    REQUIRE(r.executable == (f.app / "Contents" / "MacOS" / "ze").string());
  }
  SECTION("file system without atomic exchange") {
    const mac::SwapOps ops{[](const std::string&, const std::string&) { return ENOTSUP; }, rename_op};
    const mac::Result r = f.install(ops);
    INFO(r.error);
    REQUIRE(r.installed);
  }
  REQUIRE(f.installed_version() == "1.8.0");
  REQUIRE(f.private_mount);
  REQUIRE(f.license_input.rfind("Y", 0) == 0);
  REQUIRE(f.ran("/usr/bin/ditto"));
  REQUIRE(f.ran("/usr/bin/codesign"));
  f.require_clean();

  // The image is detached before the final check of the installed new app.
  size_t detach = 0;
  for (size_t i = 0; i < f.calls.size(); ++i)
    if (f.calls[i][0] == "/usr/bin/hdiutil" && f.calls[i][1] == "detach") detach = i;
  REQUIRE(detach > 0);
  REQUIRE(f.calls.back() == mac::plist_command(f.app.string()));
  REQUIRE(detach < f.calls.size() - 1);
}

TEST_CASE("mac: a renamed installed app keeps its name", "[mac-update]") {
  MacFixture f;
  const fs::path renamed = f.apps / "My Editor.app";
  fs::rename(f.app, renamed);
  f.app = renamed;
  const mac::Result r = f.install();
  INFO(r.error);
  REQUIRE(r.installed);
  REQUIRE(f.installed_version() == "1.8.0");
  f.require_clean();
}

TEST_CASE("mac: errors leave the installed app and clean up", "[mac-update]") {
  MacFixture f;
  SECTION("attach fails") { f.fail_step = "attach"; }
  SECTION("no app in the image") { f.missing_app = true; }
  SECTION("app in the image is a link") { f.symlink_app = true; }
  SECTION("different app") { f.offered["CFBundleIdentifier"] = "com.example.other"; }
  SECTION("older app") { f.offered["CFBundleShortVersionString"] = "1.0.0"; }
  SECTION("copy fails partway") { f.fail_step = "copy"; }
  SECTION("copy is corrupted") {
    f.after_copy = [&f] {
      for (const auto& e : fs::directory_iterator(f.apps)) {
        if (e.path() != f.app) {
          std::ofstream(e.path() / "ze.app" / "Contents" / "Info.plist")
              << info("1.8.0", "com.example.other").dump();
        }
      }
    };
  }
  SECTION("bad code signature") { f.fail_step = "codesign"; }
  SECTION("needs a newer macOS") { f.offered["LSMinimumSystemVersion"] = "99.0"; }
  SECTION("another instance already updated") {
    f.after_copy = [&f] {
      std::ofstream(f.app / "Contents" / "Info.plist") << info("1.9.0").dump();
    };
  }
  SECTION("a command runner throws") {
    f.after_copy = [] { throw std::runtime_error("simulated exception"); };
  }
  const mac::Result r = f.install();
  REQUIRE_FALSE(r.installed);
  REQUIRE_FALSE(r.error.empty());
  REQUIRE(f.installed_version() == "1.7.4");
  f.require_clean();
}

TEST_CASE("mac: detach is forced when needed; a stuck image prevents the swap", "[mac-update]") {
  MacFixture f;
  SECTION("forced detach succeeds") {
    f.fail_step = "detach";
    const mac::Result r = f.install();
    INFO(r.error);
    REQUIRE(r.installed);
    REQUIRE(f.installed_version() == "1.8.0");
    f.require_clean();
  }
  SECTION("every detach fails") {
    f.fail_step = "detach-all";
    const mac::Result r = f.install();
    REQUIRE_FALSE(r.installed);
    REQUIRE(f.installed_version() == "1.7.4");
    REQUIRE(count_entries(f.apps) == 1);
    // Never delete the contents of an image that is still mounted.
    REQUIRE(count_entries(f.temp) == 1);
    bool found = false;
    for (const auto& e : fs::directory_iterator(f.temp)) {
      found = found || fs::exists(e.path() / "image" / "ze.app");
    }
    REQUIRE(found);
  }
}

TEST_CASE("mac: unsupported locations are refused before mounting", "[mac-update]") {
  MacFixture f;
  mac::Request req = f.request();
  SECTION("bare development build") {
    req.executable = (f.root / "build" / "ze").string();
  }
  SECTION("translocated app") {
    const fs::path t = f.root / "AppTranslocation" / "ABC" / "d" / "ze.app";
    make_app(t, info("1.7.4"));
    req.executable = (t / "Contents" / "MacOS" / "ze").string();
  }
  SECTION("disk image") {
    req.executable = "/Volumes/zedit/ze.app/Contents/MacOS/ze";
  }
  SECTION("symbolic link to an app") {
    const fs::path link = f.root / "Linked.app";
    fs::create_directory_symlink(f.app, link);
    req.executable = (link / "Contents" / "MacOS" / "ze").string();
  }
  SECTION("parent folder isn't writable") {
    fs::permissions(f.apps, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
    if (::geteuid() == 0) SKIP("root can write to read-only folders");
  }
  const mac::Result r = mac::install(req, f.runner(), {exchange_op, rename_op});
  REQUIRE_FALSE(r.installed);
  REQUIRE_FALSE(r.error.empty());
  REQUIRE(f.calls.empty());
  REQUIRE(f.installed_version() == "1.7.4");
  REQUIRE(count_entries(f.temp) == 0);
}

TEST_CASE("mac: doesn't replace a different installed app", "[mac-update]") {
  MacFixture f;
  std::ofstream(f.app / "Contents" / "Info.plist") << info("1.7.4", "com.example.other").dump();
  const mac::Result r = f.install();
  REQUIRE_FALSE(r.installed);
  REQUIRE_FALSE(f.ran("/usr/bin/hdiutil"));
  f.require_clean();
}

TEST_CASE("mac: concurrent updates are refused", "[mac-update]") {
  MacFixture f;
  const int fd = ::open(f.apps.c_str(), O_RDONLY);
  REQUIRE(fd >= 0);
  REQUIRE(::flock(fd, LOCK_EX | LOCK_NB) == 0);
  const mac::Result r = f.install();
  ::close(fd);
  REQUIRE_FALSE(r.installed);
  REQUIRE(r.error.find("Another copy") != std::string::npos);
  REQUIRE(f.installed_version() == "1.7.4");
  f.require_clean();
}

TEST_CASE("mac: rollback decisions", "[mac-update]") {
  mac::SwapResult s;
  REQUIRE(mac::failure_action(s) == mac::FailureAction::RemoveStaging);
  s.installed = true;
  REQUIRE(mac::failure_action(s) == mac::FailureAction::Rollback);
  s.installed = false;
  s.preserve_staging = true;
  REQUIRE(mac::failure_action(s) == mac::FailureAction::PreserveStaging);
}

TEST_CASE("mac: swaps keep the previous app for rollback", "[mac-update]") {
  MacFixture f;
  const fs::path staging = f.apps / ".stage";
  const fs::path staged = staging / "ze.app";
  const fs::path backup = staging / "previous.app";
  make_app(staged, info("1.8.0"));
  mac::SwapOps ops{exchange_op, rename_op};

  SECTION("atomic exchange") {
    const mac::SwapResult s = mac::swap_bundles(f.app.string(), staged.string(), backup.string(), ops);
    REQUIRE(s.installed);
    REQUIRE(s.method == mac::SwapMethod::Exchange);
    REQUIRE(slurp(staged / "Contents" / "MacOS" / "ze") == "1.7.4");
    REQUIRE(mac::rollback_swap(s, f.app.string(), staged.string(), backup.string(), ops));
    REQUIRE(f.installed_version() == "1.7.4");
  }
  SECTION("two-step rename") {
    ops.exchange = [](const std::string&, const std::string&) { return EINVAL; };
    const mac::SwapResult s = mac::swap_bundles(f.app.string(), staged.string(), backup.string(), ops);
    REQUIRE(s.installed);
    REQUIRE(s.method == mac::SwapMethod::TwoStep);
    REQUIRE(f.installed_version() == "1.8.0");
    REQUIRE(slurp(backup / "Contents" / "MacOS" / "ze") == "1.7.4");
    REQUIRE(mac::rollback_swap(s, f.app.string(), staged.string(), backup.string(), ops));
    REQUIRE(f.installed_version() == "1.7.4");
  }
  SECTION("permission error doesn't try another swap") {
    ops.exchange = [](const std::string&, const std::string&) { return EPERM; };
    ops.rename = [](const std::string&, const std::string&) -> int {
      FAIL("unexpected fallback rename");
      return EIO;
    };
    const mac::SwapResult s = mac::swap_bundles(f.app.string(), staged.string(), backup.string(), ops);
    REQUIRE_FALSE(s.installed);
    REQUIRE(mac::failure_action(s) == mac::FailureAction::RemoveStaging);
    REQUIRE(f.installed_version() == "1.7.4");
  }
}

TEST_CASE("mac: failed swaps restore or preserve the previous app", "[mac-update]") {
  MacFixture f;
  mac::SwapOps ops;
  ops.exchange = [](const std::string&, const std::string&) { return ENOTSUP; };
  bool restore_fails = false;
  SECTION("the previous app is restored") {}
  SECTION("restoring the previous app fails") { restore_fails = true; }

  ops.rename = [&](const std::string& from, const std::string& to) {
    if (to == f.app.string()) {
      if (fs::path(from).filename() == "previous.app" && !restore_fails) return rename_op(from, to);
      return static_cast<int>(EIO);
    }
    return rename_op(from, to);
  };
  const mac::Result r = f.install(ops);
  REQUIRE_FALSE(r.installed);
  REQUIRE_FALSE(f.mounted);
  REQUIRE(count_entries(f.temp) == 0);
  if (!restore_fails) {
    REQUIRE(f.installed_version() == "1.7.4");
    REQUIRE(r.preserved_backup.empty());
    f.require_clean();
  } else {
    REQUIRE_FALSE(r.preserved_backup.empty());
    REQUIRE(slurp(fs::path(r.preserved_backup) / "Contents" / "MacOS" / "ze") == "1.7.4");
    REQUIRE(r.error.find(r.preserved_backup) != std::string::npos);
  }
}

TEST_CASE("mac: a failed final check rolls back the update", "[mac-update]") {
  MacFixture f;
  bool rollback_fails = false;
  bool two_step = false;
  SECTION("atomic exchange") {}
  SECTION("two-step rename") { two_step = true; }
  SECTION("rollback fails") { rollback_fails = true; }

  int exchanges = 0;
  mac::SwapOps ops;
  ops.exchange = [&](const std::string& a, const std::string& b) {
    if (two_step) return static_cast<int>(ENOTSUP);
    ++exchanges;
    if (exchanges > 1 && rollback_fails) return static_cast<int>(EIO);
    const int e = exchange_op(a, b);
    if (e == 0 && exchanges == 1) {
      std::ofstream(f.app / "Contents" / "Info.plist") << "broken";
    }
    return e;
  };
  ops.rename = [&](const std::string& a, const std::string& b) {
    const int e = rename_op(a, b);
    if (two_step && e == 0 && a != f.app.string() && b == f.app.string() &&
        fs::path(a).filename() == "ze.app") {
      std::ofstream(f.app / "Contents" / "Info.plist") << "broken";
    }
    return e;
  };
  const mac::Result r = f.install(ops);
  REQUIRE_FALSE(r.installed);
  if (!rollback_fails) {
    REQUIRE(f.installed_version() == "1.7.4");
    REQUIRE(r.error.find("previous version was restored") != std::string::npos);
    f.require_clean();
  } else {
    REQUIRE_FALSE(r.preserved_backup.empty());
    REQUIRE(slurp(fs::path(r.preserved_backup) / "Contents" / "MacOS" / "ze") == "1.7.4");
  }
}


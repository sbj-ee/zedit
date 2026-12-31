// Regressions for ways zedit could lose or corrupt text without saying so.
#include <catch2/catch_test_macros.hpp>

#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#include "zedit/core/editor.hpp"
#include "zedit/core/file_io.hpp"
#include "zedit/core/recovery.hpp"

using namespace zedit::core;
namespace fs = std::filesystem;

namespace {

// A private working directory (so relative paths can be tested) and swap dir.
struct Sandbox {
  fs::path old_cwd = fs::current_path();
  fs::path dir;
  Sandbox() {
    dir = fs::temp_directory_path() /
          ("zedit_data_loss_" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    dir = fs::canonical(dir);
    fs::current_path(dir);
    setenv("ZEDIT_SWAP_DIR", (dir / "swap").c_str(), 1);
  }
  ~Sandbox() {
    unsetenv("ZEDIT_SWAP_DIR");
    fs::current_path(old_cwd);
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
  Sandbox(const Sandbox&) = delete;
  Sandbox& operator=(const Sandbox&) = delete;
};

void put(const std::string& path, const std::string& text) {
  std::ofstream(path, std::ios::binary) << text;
}

std::string get(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void type(Editor& ed, const std::string& keys) {
  for (char c : keys) {
    if (c == '\n') {
      ed.handle_key(KeyEvent{Key::Enter, 0});
    } else if (c == '\x1b') {
      ed.handle_key(KeyEvent{Key::Escape, 0});
    } else {
      ed.handle_key(KeyEvent{Key::Char, c});
    }
  }
}

void leave_swap(const std::string& path, const std::string& text) {
  const std::string abs = absolute_path_for_swap(path);
  REQUIRE(write_swap_atomic(abs, text, baseline_for_path(abs)));
}

bool has_swap(const std::string& path) {
  return fs::exists(swap_path_for(absolute_path_for_swap(path)));
}

}  // namespace

TEST_CASE("Save refuses to overwrite a file changed on disk", "[data-loss]") {
  Sandbox box;
  put("a.txt", "one\n");
  Editor ed = Editor::open_file("a.txt");
  type(ed, "ix\x1b");
  put("a.txt", "one\nfrom elsewhere\n");

  SECTION(":w reports it and writes nothing; :w! overwrites") {
    type(ed, ":w\n");
    REQUIRE(get("a.txt") == "one\nfrom elsewhere\n");
    REQUIRE(ed.dirty());
    REQUIRE(ed.save_conflict_pending());
    REQUIRE(ed.last_error().find("changed on disk") != std::string::npos);

    type(ed, ":w!\n");
    REQUIRE(get("a.txt") == "xone\n");
    REQUIRE_FALSE(ed.dirty());
    REQUIRE_FALSE(ed.save_conflict_pending());
    REQUIRE(ed.last_error().empty());
  }
  SECTION(":wq doesn't quit; :wq! does") {
    type(ed, ":wq\n");
    REQUIRE_FALSE(ed.should_quit());
    type(ed, ":wq!\n");
    REQUIRE(ed.should_quit());
    REQUIRE(get("a.txt") == "xone\n");
  }
  SECTION("Ctrl-S reports it too") {
    ed.handle_key(KeyEvent{Key::CtrlS, 0});
    REQUIRE(get("a.txt") == "one\nfrom elsewhere\n");
    REQUIRE(ed.save_conflict_pending());
  }
  SECTION("reload takes the disk version, and undo brings the edit back") {
    REQUIRE_THROWS_AS(ed.save(), FileChangedOnDiskError);
    ed.reload_from_disk();
    REQUIRE(ed.buffer().to_string() == "one\nfrom elsewhere\n");
    REQUIRE_FALSE(ed.dirty());
    REQUIRE_FALSE(ed.save_conflict_pending());
    ed.undo();
    REQUIRE(ed.buffer().to_string() == "xone\n");
    REQUIRE_NOTHROW(ed.save());
  }
}

TEST_CASE("Save doesn't cry wolf about changes on disk", "[data-loss]") {
  Sandbox box;
  put("a.txt", "one\n");
  Editor ed = Editor::open_file("a.txt");
  type(ed, "ix\x1b");

  SECTION("repeated saves") {
    REQUIRE_NOTHROW(ed.save());
    type(ed, "iy\x1b");
    REQUIRE_NOTHROW(ed.save());
  }
  SECTION("the disk already holds the buffer's text") {
    put("a.txt", "xone\n");
    REQUIRE_NOTHROW(ed.save());
  }
  SECTION("the file was only touched") {
    fs::last_write_time("a.txt", fs::last_write_time("a.txt") + std::chrono::seconds(10));
    REQUIRE_NOTHROW(ed.save());
    REQUIRE(get("a.txt") == "xone\n");
  }
  SECTION("the file was deleted") {
    fs::remove("a.txt");
    REQUIRE_NOTHROW(ed.save());
    REQUIRE(get("a.txt") == "xone\n");
  }
  SECTION("a successful save clears an earlier status-bar error") {
    ed.report_error("earlier error");
    REQUIRE_NOTHROW(ed.save());
    REQUIRE(ed.last_error().empty());
  }
}

TEST_CASE("A new file that appears on disk before the first save is a conflict", "[data-loss]") {
  Sandbox box;
  Editor from_cli = Editor::new_file("new.txt");
  type(from_cli, "imine\x1b");
  Editor from_e;
  from_e.open_buffer("new.txt");
  type(from_e, "imine\x1b");
  put("new.txt", "theirs");
  REQUIRE_THROWS_AS(from_cli.save(), FileChangedOnDiskError);
  REQUIRE_THROWS_AS(from_e.save(), FileChangedOnDiskError);
  REQUIRE(get("new.txt") == "theirs");
}

TEST_CASE("Undo after recovery returns the on-disk text", "[data-loss][recovery]") {
  Sandbox box;
  put("a.txt", "short\n");
  leave_swap("a.txt", "a much longer recovered text body\n");
  Editor ed = Editor::open_file("a.txt");
  ed.accept_recovery();
  REQUIRE(ed.buffer().to_string() == "a much longer recovered text body\n");
  REQUIRE(ed.dirty());
  ed.undo();
  REQUIRE(ed.buffer().to_string() == "short\n");
  ed.redo();
  REQUIRE(ed.buffer().to_string() == "a much longer recovered text body\n");
}

TEST_CASE("An existing file that can't be read never becomes an empty buffer", "[data-loss]") {
  Sandbox box;
  Editor ed;

  SECTION("a directory") {
    fs::create_directory("sub");
    REQUIRE_THROWS_AS(ed.open_buffer("sub"), FileUnreadableError);
    REQUIRE_THROWS_AS(Editor::open_file("sub"), FileUnreadableError);
    type(ed, ":e sub\n");
    REQUIRE_FALSE(ed.last_error().empty());
  }
  SECTION("no read permission") {
    if (::geteuid() == 0) {
      SKIP("root can read everything");
    }
    put("secret.txt", "keep me\n");
    REQUIRE(::chmod("secret.txt", 0) == 0);
    type(ed, ":e secret.txt\n");
    REQUIRE_FALSE(ed.last_error().empty());
  }
  REQUIRE(ed.buffer_count() == 1);
  REQUIRE(ed.filename().empty());
}

TEST_CASE("A missing file is still a new file", "[data-loss]") {
  Sandbox box;
  Editor ed;
  REQUIRE_NOTHROW(ed.open_buffer("missing.txt"));
  REQUIRE(ed.filename() == "missing.txt");
}

TEST_CASE("One file is one buffer, however its path is spelled", "[data-loss][buffers]") {
  Sandbox box;
  put("a.txt", "a\n");
  put("b.txt", "b\n");
  fs::create_symlink("a.txt", "link.txt");
  Editor ed = Editor::open_file("a.txt");
  const std::string spellings[] = {"./a.txt", (box.dir / "a.txt").string(), "link.txt"};
  for (const std::string& path : spellings) {
    ed.open_buffer(path);
    REQUIRE(ed.buffer_count() == 1);
  }

  SECTION("also before the file exists") {
    ed.open_buffer("new.txt");
    ed.open_buffer("./new.txt");
    ed.open_buffer((box.dir / "new.txt").string());
    REQUIRE(ed.buffer_count() == 2);
  }
  SECTION("Save As onto another open buffer's file is refused") {
    ed.open_buffer("b.txt");
    REQUIRE_THROWS_AS(ed.save_as("./a.txt"), FileIoError);
    REQUIRE(ed.filename() == "b.txt");
    REQUIRE(get("a.txt") == "a\n");
  }
}

TEST_CASE("A failed Save As keeps the buffer's old name", "[data-loss]") {
  Sandbox box;
  put("a.txt", "a\n");
  Editor ed = Editor::open_file("a.txt");
  REQUIRE_THROWS_AS(ed.save_as("no/such/dir/b.txt"), FileIoError);
  REQUIRE(ed.filename() == "a.txt");
}

TEST_CASE("Ex commands that do nothing say so", "[data-loss][command-line]") {
  Editor ed;
  type(ed, "ix\x1b");
  for (const std::string cmd : {"w other.txt", "qa", "wa", "%s/a/b/"}) {
    type(ed, ":" + cmd + "\n");
    REQUIRE(ed.last_error() == "E492: Not an editor command: " + cmd);
  }
  type(ed, ":bd\n");
  REQUIRE(ed.last_error().rfind("E89", 0) == 0);
  REQUIRE(ed.dirty());
  type(ed, ":\n");
  REQUIRE(ed.last_error().empty());
}

TEST_CASE("Deliberately discarded changes aren't offered for recovery", "[data-loss][recovery]") {
  Sandbox box;
  put("a.txt", "a\n");
  put("b.txt", "b\n");
  Editor ed = Editor::open_file("a.txt");
  type(ed, "ix\x1b");
  ed.flush_recovery();
  REQUIRE(has_swap("a.txt"));

  SECTION("discard_buffer") {
    ed.discard_buffer();
    REQUIRE_FALSE(has_swap("a.txt"));
  }
  SECTION(":q! drops every dirty buffer's swap, not a clean one's") {
    leave_swap("b.txt", "someone else's\n");
    ed.open_buffer("b.txt");
    type(ed, ":q!\n");
    REQUIRE(ed.should_quit());
    REQUIRE_FALSE(has_swap("a.txt"));
    REQUIRE(has_swap("b.txt"));
  }
  SECTION("closing without a choice keeps it") {
    { Editor gone = std::move(ed); }
    REQUIRE(has_swap("a.txt"));
  }
  SECTION(":q! does not delete a swap owned by another instance") {
    // Another instance writes a newer swap for a.txt after ed's flush.
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    leave_swap("a.txt", "other instance's edits\n");
    type(ed, ":q!\n");
    REQUIRE(ed.should_quit());
    REQUIRE(has_swap("a.txt"));
  }
  SECTION(":q! before this buffer ever flushed keeps another instance's swap") {
    Editor ed2 = Editor::open_file("b.txt");
    type(ed2, "iy\x1b");
    leave_swap("b.txt", "other instance's edits\n");
    type(ed2, ":q!\n");
    REQUIRE(ed2.should_quit());
    REQUIRE(has_swap("b.txt"));
  }
  SECTION(":q! after accepting recovery deletes the recovered swap") {
    leave_swap("b.txt", "recovered text\n");
    Editor ed2 = Editor::open_file("b.txt");
    ed2.accept_recovery();
    type(ed2, ":q!\n");
    REQUIRE(ed2.should_quit());
    REQUIRE_FALSE(has_swap("b.txt"));
  }
}

TEST_CASE("discard_buffer clears a pending save conflict", "[data-loss]") {
  Sandbox box;
  put("a.txt", "one\n");
  Editor ed = Editor::open_file("a.txt");
  type(ed, "ix\x1b");
  put("a.txt", "changed\n");
  REQUIRE_THROWS_AS(ed.save(), FileChangedOnDiskError);
  REQUIRE(ed.save_conflict_pending());
  ed.discard_buffer();
  REQUIRE_FALSE(ed.save_conflict_pending());
}

TEST_CASE("Every opened file's swap is offered, in order", "[data-loss][recovery]") {
  Sandbox box;
  put("a.txt", "a\n");
  put("b.txt", "b\n");
  leave_swap("a.txt", "recovered a\n");
  leave_swap("b.txt", "recovered b\n");
  Editor ed = Editor::open_file("a.txt");
  ed.diff_with("b.txt");

  REQUIRE(ed.pending_recovery()->path == absolute_path_for_swap("a.txt"));
  ed.accept_recovery();
  REQUIRE(ed.filename() == "a.txt");
  REQUIRE(ed.buffer().to_string() == "recovered a\n");
  REQUIRE(ed.is_diffing());

  REQUIRE(ed.pending_recovery()->path == absolute_path_for_swap("b.txt"));
  ed.accept_recovery();
  REQUIRE(ed.filename() == "b.txt");
  REQUIRE(ed.buffer().to_string() == "recovered b\n");
  REQUIRE(ed.window_count() == 2);
  REQUIRE_FALSE(ed.pending_recovery().has_value());
}

TEST_CASE("A swap for a file that doesn't exist is offered", "[data-loss][recovery]") {
  Sandbox box;
  leave_swap("never_saved.txt", "text\n");
  Editor ed = Editor::new_file("never_saved.txt");
  REQUIRE(ed.pending_recovery().has_value());
}

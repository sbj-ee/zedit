// Where the Open / Save As file dialogs start browsing (1.13.2).
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#include "dialog_directory.hpp"
#include "zedit/core/editor.hpp"
#include "zedit/core/file_io.hpp"

using zedit::core::Editor;
using zedit::frontend::choose_dialog_directory;
using zedit::frontend::DialogDirectoryMemory;
namespace fs = std::filesystem;

namespace {

fs::path fresh_dir(const std::string& name) {
  fs::path dir = fs::temp_directory_path() / ("zedit_dialog_dir_" + name);
  fs::remove_all(dir);
  fs::create_directories(dir);
  return fs::canonical(dir);
}

fs::path make_file(const fs::path& dir, const std::string& name) {
  fs::create_directories(dir);
  fs::path p = dir / name;
  std::ofstream(p) << "hello\n";
  return p;
}

std::string canon(const fs::path& p) { return fs::canonical(p).string(); }

}  // namespace

TEST_CASE("dialog directory: a buffer with a path starts in that file's directory",
          "[dialog_directory]") {
  fs::path root = fresh_dir("buffer_path");
  fs::path a = make_file(root / "docs", "a.txt");
  fs::path b = make_file(root / "other", "b.txt");
  // The buffer's own directory wins over the last opened directory.
  CHECK(choose_dialog_directory(a.string(), canon(b.parent_path()), canon(root)) ==
        canon(a.parent_path()));
}

TEST_CASE("dialog directory: after closing the file, fall back to the last opened directory",
          "[dialog_directory]") {
  fs::path root = fresh_dir("closed");
  fs::path a = make_file(root / "project", "a.txt");
  fs::path start = root / "start";
  fs::create_directories(start);

  Editor ed = Editor::open_file(a.string());
  DialogDirectoryMemory memory;
  memory.observe(ed);
  REQUIRE(memory.last_opened_dir() == canon(a.parent_path()));
  CHECK(choose_dialog_directory(ed.filename(), memory.last_opened_dir(), canon(start)) ==
        canon(a.parent_path()));

  ed.close_buffer();
  memory.observe(ed);
  REQUIRE(ed.filename().empty());
  // Stephen's case: the dialog used to go back to $HOME here.
  CHECK(choose_dialog_directory(ed.filename(), memory.last_opened_dir(), canon(start)) ==
        canon(a.parent_path()));
}

TEST_CASE("dialog directory: a deleted last opened directory is skipped",
          "[dialog_directory]") {
  fs::path root = fresh_dir("deleted");
  fs::path a = make_file(root / "gone", "a.txt");
  fs::path start = root / "start";
  fs::create_directories(start);

  DialogDirectoryMemory memory;
  memory.note_opened(a.string());
  REQUIRE(memory.last_opened_dir() == canon(a.parent_path()));
  fs::remove_all(a.parent_path());
  CHECK(choose_dialog_directory("", memory.last_opened_dir(), canon(start)) == canon(start));

  // A buffer whose own directory was deleted is skipped the same way.
  fs::path b = make_file(root / "kept", "b.txt");
  memory.note_opened(b.string());
  fs::path c = make_file(root / "vanished", "c.txt");
  fs::remove_all(c.parent_path());
  CHECK(choose_dialog_directory(c.string(), memory.last_opened_dir(), canon(start)) ==
        canon(b.parent_path()));
}

TEST_CASE("dialog directory: an unnamed buffer with nothing opened this session uses the start directory",
          "[dialog_directory]") {
  fs::path root = fresh_dir("unnamed");
  Editor ed;
  DialogDirectoryMemory memory;
  memory.observe(ed);
  CHECK(memory.last_opened_dir().empty());
  CHECK(choose_dialog_directory(ed.filename(), memory.last_opened_dir(), canon(root)) ==
        canon(root));

  // File > New makes another unnamed buffer; still nothing to remember.
  ed.new_buffer();
  memory.observe(ed);
  CHECK(memory.last_opened_dir().empty());
  CHECK(choose_dialog_directory(ed.filename(), memory.last_opened_dir(), canon(root)) ==
        canon(root));
}

TEST_CASE("dialog directory: Save As updates the last opened directory", "[dialog_directory]") {
  fs::path root = fresh_dir("save_as");
  fs::path a = make_file(root / "first", "a.txt");
  fs::path dest_dir = root / "second";
  fs::create_directories(dest_dir);
  fs::path start = root / "start";
  fs::create_directories(start);

  Editor ed = Editor::open_file(a.string());
  DialogDirectoryMemory memory;
  memory.observe(ed);
  REQUIRE(memory.last_opened_dir() == canon(a.parent_path()));

  ed.save_as((dest_dir / "renamed.txt").string());
  memory.observe(ed);
  CHECK(memory.last_opened_dir() == canon(dest_dir));

  ed.close_buffer();
  memory.observe(ed);
  CHECK(choose_dialog_directory(ed.filename(), memory.last_opened_dir(), canon(start)) ==
        canon(dest_dir));

  // Save As on an unnamed buffer counts too.
  fs::path third = root / "third";
  fs::create_directories(third);
  ed.new_buffer();
  ed.save_as((third / "fresh.txt").string());
  memory.observe(ed);
  CHECK(memory.last_opened_dir() == canon(third));
}

TEST_CASE("dialog directory: :e and switching buffers", "[dialog_directory]") {
  fs::path root = fresh_dir("edit_cmd");
  fs::path a = make_file(root / "one", "a.txt");
  fs::path b = make_file(root / "two", "b.txt");

  Editor ed;
  DialogDirectoryMemory memory;
  memory.observe(ed);
  ed.open_buffer(a.string());  // what :e does
  memory.observe(ed);
  CHECK(memory.last_opened_dir() == canon(a.parent_path()));
  ed.open_buffer(b.string());
  memory.observe(ed);
  CHECK(memory.last_opened_dir() == canon(b.parent_path()));

  // Switching back to an already open buffer is not a new open.
  ed.open_buffer(a.string());
  memory.observe(ed);
  CHECK(ed.filename() == a.string());
  CHECK(memory.last_opened_dir() == canon(b.parent_path()));
  // ...but the dialog still starts in the current buffer's directory.
  CHECK(choose_dialog_directory(ed.filename(), memory.last_opened_dir(), canon(root)) ==
        canon(a.parent_path()));
}

TEST_CASE("dialog directory: falls back to the start directory", "[dialog_directory]") {
  fs::path root = fresh_dir("start");
  CHECK(choose_dialog_directory("", "", root.string()) == root.string());
  CHECK(choose_dialog_directory("", (root / "missing").string(), root.string()) ==
        root.string());

  // A relative buffer path resolves against the current directory.
  fs::path cwd = fs::current_path();
  fs::current_path(root);
  make_file(root, "rel.txt");
  CHECK(choose_dialog_directory("rel.txt", "", "/nonexistent-start") == canon(root));
  fs::current_path(cwd);
}

#include <catch2/catch_test_macros.hpp>

#include <signal.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "zedit/core/diff.hpp"
#include "zedit/core/editor.hpp"
#include "zedit/core/git_diff.hpp"

using zedit::core::DiffLineStatus;
using zedit::core::Editor;
using zedit::core::git_head_content;

namespace {

namespace fs = std::filesystem;

// Scratch directories, one per call. ctest runs every TEST_CASE as a
// separate process, in parallel under -j, so a shared fixed directory let
// one test's remove_all() delete another test's files mid-run. Names carry
// the pid (keeps processes apart) and a counter (keeps calls within one
// process apart).
//
// They're removed when the process exits normally. A crash or a ctest
// timeout skips that, so the first call in each process also sweeps
// directories left behind by processes that are no longer running.
constexpr const char* kScratchPrefix = "zedit_test_git_diff_";

struct ScratchDirs {
  std::vector<fs::path> dirs;
  ~ScratchDirs() {
    std::error_code ec;
    for (const auto& d : dirs) fs::remove_all(d, ec);
  }
};

// Removes <prefix><name>_<pid>_<n> directories whose pid isn't running.
void sweep_stale_scratch_dirs() {
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(fs::temp_directory_path(), ec)) {
    const std::string name = entry.path().filename().string();
    if (name.rfind(kScratchPrefix, 0) != 0) continue;
    const size_t last = name.rfind('_');
    if (last == std::string::npos || last == 0) continue;
    const size_t pid_start = name.rfind('_', last - 1);
    if (pid_start == std::string::npos) continue;
    const std::string pid_text = name.substr(pid_start + 1, last - pid_start - 1);
    if (pid_text.empty() || pid_text.find_first_not_of("0123456789") != std::string::npos) {
      continue;
    }
    const pid_t pid = static_cast<pid_t>(std::stol(pid_text));
    if (pid == ::getpid()) continue;
    if (::kill(pid, 0) == 0 || errno == EPERM) continue;  // still running
    std::error_code rm_ec;
    fs::remove_all(entry.path(), rm_ec);
  }
}

fs::path make_scratch_dir(const std::string& name) {
  static ScratchDirs scratch;
  static int counter = 0;
  static const bool swept = (sweep_stale_scratch_dirs(), true);
  (void)swept;
  fs::path dir = fs::temp_directory_path() /
                 (kScratchPrefix + name + "_" + std::to_string(::getpid()) + "_" +
                  std::to_string(counter++));
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  scratch.dirs.push_back(dir);
  return dir;
}

// Sets up a scratch git repo with one committed file, for tests to read
// back via git_head_content(). std::system() (rather than
// zedit::core::Subprocess) is fine here -- this is test fixture setup,
// not the shipped code path being tested.
fs::path make_repo_with_committed_file(const std::string& filename, const std::string& content) {
  fs::path dir = make_scratch_dir("repo");

  fs::path file_path = dir / filename;
  std::ofstream(file_path) << content;

  std::string cmd = "cd '" + dir.string() + "'" +
                     " && git init -q"
                     " && git -c user.email=test@test.com -c user.name=test add " +
                     filename +
                     " && git -c user.email=test@test.com -c user.name=test commit -q -m init";
  int rc = std::system(cmd.c_str());  // test scaffolding, not shipped code
  REQUIRE(rc == 0);
  return file_path;
}

}  // namespace

TEST_CASE("git_head_content returns a tracked file's committed content", "[git-diff]") {
  fs::path file = make_repo_with_committed_file("tracked.txt", "line one\nline two\n");
  auto content = git_head_content(file.string());
  REQUIRE(content.has_value());
  REQUIRE(*content == "line one\nline two\n");
}

TEST_CASE("git_head_content reads from HEAD, not the working tree", "[git-diff]") {
  fs::path file = make_repo_with_committed_file("tracked.txt", "original\n");
  std::ofstream(file) << "changed on disk, not committed\n";

  auto content = git_head_content(file.string());
  REQUIRE(content.has_value());
  REQUIRE(*content == "original\n");
}

TEST_CASE("git_head_content returns nullopt for a file outside any git repo", "[git-diff]") {
  fs::path dir = make_scratch_dir("no_repo");
  fs::path file = dir / "untracked.txt";
  std::ofstream(file) << "hello\n";

  REQUIRE_FALSE(git_head_content(file.string()).has_value());
}

TEST_CASE("Editor::git_diff_status flags edited lines against the git HEAD version",
          "[git-diff][editor]") {
  fs::path file = make_repo_with_committed_file("tracked.txt", "a\nb\nc\n");

  Editor ed = Editor::open_file(file.string());
  ed.set_cursor(zedit::core::Cursor{1, 0});
  ed.erase_range(ed.cursor_offset(), 1);
  ed.insert_text(ed.cursor_offset(), "x");  // "a\nb\nc\n" -> "a\nx\nc\n", unsaved

  auto status = ed.git_diff_status();
  // 4 entries, not 3: a trailing "\n" gives both sides a final empty
  // line in this codebase's line-splitting convention (same reason the
  // status bar's line count is one more than `wc -l` reports).
  REQUIRE(status == std::vector<DiffLineStatus>{DiffLineStatus::Unchanged, DiffLineStatus::Added,
                                                 DiffLineStatus::Unchanged,
                                                 DiffLineStatus::Unchanged});
}

TEST_CASE("Editor::git_diff_status returns empty for a file outside any git repo",
          "[git-diff][editor]") {
  fs::path dir = make_scratch_dir("editor_no_repo");
  fs::path file = dir / "untracked.txt";
  std::ofstream(file) << "hello\n";

  Editor ed = Editor::open_file(file.string());
  REQUIRE(ed.git_diff_status().empty());
}

TEST_CASE("Editor::git_diff_status is cached until the buffer changes", "[git-diff][editor]") {
  fs::path file = make_repo_with_committed_file("cached.txt", "a\nb\nc\n");
  Editor ed = Editor::open_file(file.string());

  const auto* first = &ed.git_diff_status();
  REQUIRE(*first == std::vector<DiffLineStatus>(4, DiffLineStatus::Unchanged));
  // Same frame, no edit: the cached vector comes back without recomputing.
  REQUIRE(&ed.git_diff_status() == first);

  ed.set_cursor(zedit::core::Cursor{0, 0});
  ed.insert_text(ed.cursor_offset(), "new\n");
  REQUIRE(ed.git_diff_status() ==
          std::vector<DiffLineStatus>{DiffLineStatus::Added, DiffLineStatus::Unchanged,
                                      DiffLineStatus::Unchanged, DiffLineStatus::Unchanged,
                                      DiffLineStatus::Unchanged});

  ed.erase_range(0, 4);  // back to the committed text
  REQUIRE(ed.git_diff_status() == std::vector<DiffLineStatus>(4, DiffLineStatus::Unchanged));
}

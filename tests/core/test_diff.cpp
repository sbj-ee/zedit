#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <random>
#include <string>
#include <vector>

#include "zedit/core/diff.hpp"

using zedit::core::diff_lines;
using zedit::core::DiffLineStatus;

TEST_CASE("identical sequences are entirely unchanged", "[diff]") {
  std::vector<std::string> a = {"one", "two", "three"};
  std::vector<std::string> b = {"one", "two", "three"};
  auto result = diff_lines(a, b);
  for (auto s : result.left) REQUIRE(s == DiffLineStatus::Unchanged);
  for (auto s : result.right) REQUIRE(s == DiffLineStatus::Unchanged);
}

TEST_CASE("a fully-added sequence marks every right line as Added", "[diff]") {
  std::vector<std::string> a = {};
  std::vector<std::string> b = {"x", "y"};
  auto result = diff_lines(a, b);
  REQUIRE(result.left.empty());
  REQUIRE(result.right == std::vector<DiffLineStatus>{DiffLineStatus::Added, DiffLineStatus::Added});
}

TEST_CASE("a fully-removed sequence marks every left line as Removed", "[diff]") {
  std::vector<std::string> a = {"x", "y"};
  std::vector<std::string> b = {};
  auto result = diff_lines(a, b);
  REQUIRE(result.right.empty());
  REQUIRE(result.left ==
          std::vector<DiffLineStatus>{DiffLineStatus::Removed, DiffLineStatus::Removed});
}

TEST_CASE("a single changed line in the middle is Removed on the left and Added on the right",
          "[diff]") {
  std::vector<std::string> a = {"a", "b", "c"};
  std::vector<std::string> b = {"a", "x", "c"};
  auto result = diff_lines(a, b);
  REQUIRE(result.left == std::vector<DiffLineStatus>{DiffLineStatus::Unchanged,
                                                       DiffLineStatus::Removed,
                                                       DiffLineStatus::Unchanged});
  REQUIRE(result.right == std::vector<DiffLineStatus>{DiffLineStatus::Unchanged,
                                                        DiffLineStatus::Added,
                                                        DiffLineStatus::Unchanged});
}

TEST_CASE("an inserted line shows only as Added, surrounding lines stay Unchanged", "[diff]") {
  std::vector<std::string> a = {"a", "b"};
  std::vector<std::string> b = {"a", "new", "b"};
  auto result = diff_lines(a, b);
  REQUIRE(result.left == std::vector<DiffLineStatus>{DiffLineStatus::Unchanged,
                                                       DiffLineStatus::Unchanged});
  REQUIRE(result.right == std::vector<DiffLineStatus>{
                              DiffLineStatus::Unchanged, DiffLineStatus::Added, DiffLineStatus::Unchanged});
}

TEST_CASE("both sequences empty produces empty results", "[diff]") {
  auto result = diff_lines({}, {});
  REQUIRE(result.left.empty());
  REQUIRE(result.right.empty());
}

namespace {

// Reference LCS length via the old O(N*M) table, to check Myers finds an
// optimal alignment.
size_t lcs_length(const std::vector<std::string>& a, const std::vector<std::string>& b) {
  std::vector<std::vector<size_t>> dp(a.size() + 1, std::vector<size_t>(b.size() + 1, 0));
  for (size_t i = a.size(); i-- > 0;) {
    for (size_t j = b.size(); j-- > 0;) {
      dp[i][j] = a[i] == b[j] ? dp[i + 1][j + 1] + 1 : std::max(dp[i + 1][j], dp[i][j + 1]);
    }
  }
  return dp[0][0];
}

// Checks the result is a valid alignment (Unchanged lines pair up in order
// with equal text) and returns how many lines it keeps.
size_t checked_unchanged(const std::vector<std::string>& a, const std::vector<std::string>& b,
                         const zedit::core::DiffResult& r) {
  std::vector<std::string> kept_a;
  std::vector<std::string> kept_b;
  for (size_t i = 0; i < a.size(); ++i) {
    if (r.left[i] == DiffLineStatus::Unchanged) kept_a.push_back(a[i]);
    REQUIRE(r.left[i] != DiffLineStatus::Added);
  }
  for (size_t j = 0; j < b.size(); ++j) {
    if (r.right[j] == DiffLineStatus::Unchanged) kept_b.push_back(b[j]);
    REQUIRE(r.right[j] != DiffLineStatus::Removed);
  }
  REQUIRE(kept_a == kept_b);
  return kept_a.size();
}

}  // namespace

TEST_CASE("Myers diff matches the LCS optimum on random inputs", "[diff]") {
  std::mt19937 rng(12345);
  for (int iter = 0; iter < 500; ++iter) {
    std::uniform_int_distribution<int> len(0, 25);
    std::uniform_int_distribution<int> alpha(0, 3);
    std::vector<std::string> a(static_cast<size_t>(len(rng)));
    std::vector<std::string> b(static_cast<size_t>(len(rng)));
    for (auto& s : a) s = std::string(1, static_cast<char>('a' + alpha(rng)));
    for (auto& s : b) s = std::string(1, static_cast<char>('a' + alpha(rng)));
    auto r = diff_lines(a, b);
    REQUIRE(r.left.size() == a.size());
    REQUIRE(r.right.size() == b.size());
    REQUIRE(checked_unchanged(a, b, r) == lcs_length(a, b));
  }
}

TEST_CASE("diff of a large file with a few edits is fast and exact", "[diff]") {
  std::vector<std::string> a;
  for (int i = 0; i < 50000; ++i) a.push_back("line " + std::to_string(i));
  std::vector<std::string> b = a;
  b[10] = "changed";
  b.insert(b.begin() + 25000, "inserted");
  b.erase(b.begin() + 40000);

  auto start = std::chrono::steady_clock::now();
  auto r = diff_lines(a, b);
  auto elapsed = std::chrono::steady_clock::now() - start;
  // The old O(N*M) table would need 2.5e9 cells here.
  REQUIRE(elapsed < std::chrono::seconds(2));
  REQUIRE(checked_unchanged(a, b, r) == a.size() - 2);
  REQUIRE(r.right[10] == DiffLineStatus::Added);
  REQUIRE(r.right[25000] == DiffLineStatus::Added);
  REQUIRE(r.left[10] == DiffLineStatus::Removed);
}

TEST_CASE("compute_aligned_diff inserts filler rows for insertions and deletions", "[diff]") {
  using zedit::core::compute_aligned_diff;

  SECTION("insertion adds fillers on the left") {
    auto a = compute_aligned_diff({"a", "d"}, {"a", "b", "c", "d"});
    REQUIRE_FALSE(a.timed_out);
    REQUIRE(a.rows.size() == 4);
    REQUIRE(a.rows[0].left_line == 0);
    REQUIRE(a.rows[0].right_line == 0);
    REQUIRE_FALSE(a.rows[1].left_line.has_value());
    REQUIRE(a.rows[1].right_line == 1);
    REQUIRE(a.rows[1].right_status == DiffLineStatus::Added);
    REQUIRE_FALSE(a.rows[2].left_line.has_value());
    REQUIRE(a.rows[2].right_line == 2);
    REQUIRE(a.rows[3].left_line == 1);
    REQUIRE(a.rows[3].right_line == 3);
    REQUIRE(a.left_line_to_row == std::vector<size_t>{0, 3});
    REQUIRE(a.right_line_to_row == std::vector<size_t>{0, 1, 2, 3});
    REQUIRE(a.hunks.size() == 1);
    REQUIRE(a.hunks[0].start_row == 1);
    REQUIRE(a.hunks[0].end_row == 3);
  }

  SECTION("deletion adds fillers on the right") {
    auto a = compute_aligned_diff({"a", "b", "c", "d"}, {"a", "d"});
    REQUIRE(a.rows.size() == 4);
    REQUIRE(a.rows[1].left_line == 1);
    REQUIRE(a.rows[1].left_status == DiffLineStatus::Removed);
    REQUIRE_FALSE(a.rows[1].right_line.has_value());
    REQUIRE(a.rows[2].left_line == 2);
    REQUIRE_FALSE(a.rows[2].right_line.has_value());
    REQUIRE(a.rows[3].left_line == 3);
    REQUIRE(a.rows[3].right_line == 1);
    REQUIRE(a.hunks.size() == 1);
    REQUIRE(a.hunks[0].start_row == 1);
    REQUIRE(a.hunks[0].end_row == 3);
  }

  SECTION("substitution pairs removed and added on the same visual row with excess fillers") {
    auto a = compute_aligned_diff({"same", "old1", "tail"}, {"same", "new1", "new2", "tail"});
    REQUIRE(a.rows.size() == 4);
    REQUIRE(a.rows[1].left_line == 1);
    REQUIRE(a.rows[1].right_line == 1);
    REQUIRE(a.rows[1].left_status == DiffLineStatus::Removed);
    REQUIRE(a.rows[1].right_status == DiffLineStatus::Added);
    REQUIRE_FALSE(a.rows[2].left_line.has_value());
    REQUIRE(a.rows[2].right_line == 2);
    REQUIRE(a.rows[2].right_status == DiffLineStatus::Added);
    REQUIRE(a.rows[3].left_line == 2);
    REQUIRE(a.rows[3].right_line == 3);
    REQUIRE(a.hunks.size() == 1);
    REQUIRE(a.hunks[0].start_row == 1);
    REQUIRE(a.hunks[0].end_row == 3);
  }

  SECTION("identical and empty inputs") {
    auto same = compute_aligned_diff({"x", "y"}, {"x", "y"});
    REQUIRE(same.rows.size() == 2);
    REQUIRE(same.hunks.empty());

    auto empty = compute_aligned_diff({}, {});
    REQUIRE(empty.rows.empty());
    REQUIRE(empty.hunks.empty());
  }
}

TEST_CASE("compute_aligned_diff ignores a single trailing CR and handles UTF-8", "[diff]") {
  using zedit::core::compute_aligned_diff;

  auto crlf = compute_aligned_diff({"hello\r", "caf\xc3\xa9\r", "old"},
                                   {"hello", "caf\xc3\xa9", "new\r"});
  REQUIRE_FALSE(crlf.timed_out);
  REQUIRE(crlf.rows.size() == 3);
  REQUIRE(crlf.rows[0].left_status == DiffLineStatus::Unchanged);
  REQUIRE(crlf.rows[0].right_status == DiffLineStatus::Unchanged);
  REQUIRE(crlf.rows[1].left_status == DiffLineStatus::Unchanged);
  REQUIRE(crlf.rows[1].right_status == DiffLineStatus::Unchanged);
  REQUIRE(crlf.rows[2].left_status == DiffLineStatus::Removed);
  REQUIRE(crlf.rows[2].right_status == DiffLineStatus::Added);
  REQUIRE(crlf.hunks.size() == 1);

  auto utf8_changed = compute_aligned_diff({"caf\xc3\xa9"}, {"caf\xc3\xa8"});
  REQUIRE(utf8_changed.hunks.size() == 1);
  REQUIRE(utf8_changed.rows[0].left_status == DiffLineStatus::Removed);
  REQUIRE(utf8_changed.rows[0].right_status == DiffLineStatus::Added);
}

TEST_CASE("is_binary_content detects NUL bytes within the first 8 KB", "[diff]") {
  using zedit::core::is_binary_content;

  REQUIRE_FALSE(is_binary_content("plain text\nwith utf-8 caf\xc3\xa9\n"));
  std::string with_nul = "abc";
  with_nul.push_back('\0');
  with_nul += "def";
  REQUIRE(is_binary_content(with_nul));

  std::string late_nul(9000, 'a');
  late_nul[8500] = '\0';
  REQUIRE_FALSE(is_binary_content(late_nul));
}

TEST_CASE("compute_aligned_diff stops cleanly when step budget is exceeded", "[diff]") {
  using zedit::core::compute_aligned_diff;
  using zedit::core::DiffOptions;

  std::vector<std::string> a, b;
  for (int i = 0; i < 200; ++i) {
    a.push_back("left_" + std::to_string(i));
    b.push_back("right_" + std::to_string(i));
  }
  DiffOptions opts;
  opts.max_steps = 5;
  auto res = compute_aligned_diff(a, b, opts);
  REQUIRE(res.timed_out);
  REQUIRE(res.rows.empty());
  REQUIRE(res.hunks.empty());
}

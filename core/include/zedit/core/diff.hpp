#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zedit::core {

enum class DiffLineStatus { Unchanged, Removed, Added };

struct DiffResult {
  std::vector<DiffLineStatus> left;   // one entry per line in `left`; Unchanged or Removed
  std::vector<DiffLineStatus> right;  // one entry per line in `right`; Unchanged or Added
};

// One visual row of an aligned two-file diff. Either side may be empty
// (std::nullopt), representing a display-only alignment filler row that
// keeps matching lines horizontally aligned across the two panes.
struct AlignedDiffRow {
  std::optional<size_t> left_line;
  std::optional<size_t> right_line;
  DiffLineStatus left_status = DiffLineStatus::Unchanged;
  DiffLineStatus right_status = DiffLineStatus::Unchanged;
};

// A contiguous run of non-unchanged rows in AlignedDiff::rows, used for
// next/previous change navigation (]c / [c, Alt+Down / Alt+Up).
struct DiffHunk {
  size_t start_row = 0;  // inclusive index into AlignedDiff::rows
  size_t end_row = 0;    // exclusive index into AlignedDiff::rows
  // First real buffer line to place the cursor on when jumping to this
  // hunk in the left or right pane (falls back to the nearest real line
  // when a side has only fillers in the hunk).
  std::optional<size_t> left_start_line;
  std::optional<size_t> right_start_line;
};

struct AlignedDiff {
  std::vector<AlignedDiffRow> rows;
  std::vector<DiffHunk> hunks;
  // Maps a 0-based buffer line index to its visual row index in `rows`.
  std::vector<size_t> left_line_to_row;
  std::vector<size_t> right_line_to_row;
  // True if the diff exceeded its time/step budget; when true, `rows` and
  // `hunks` are left empty so the caller can show both panes unhighlighted.
  bool timed_out = false;
};

struct DiffOptions {
  // Ignore a single trailing '\r' when comparing lines so CRLF vs. LF files
  // with identical text do not light up every line.
  bool ignore_trailing_cr = true;
  // Wall-clock budget for Myers bisect (0 = unlimited).
  std::chrono::milliseconds time_budget{500};
  // Optional deterministic cap on bisect iterations (0 = unlimited);
  // primarily for unit tests to exercise the timeout path reliably.
  size_t max_steps = 0;
};

// Line-based diff via a longest-common-subsequence alignment: lines in the
// LCS are Unchanged on both sides; everything else is Removed (left-only)
// or Added (right-only). Myers' algorithm with common prefix/suffix
// trimming: O((N+M)·D) time for D differing lines, linear space.
DiffResult diff_lines(const std::vector<std::string>& left, const std::vector<std::string>& right);

// Computes a full aligned row table + hunk list for two-file compare mode,
// honoring `options` (trailing-CR normalization and time/step budget).
AlignedDiff compute_aligned_diff(const std::vector<std::string>& left,
                                 const std::vector<std::string>& right,
                                 const DiffOptions& options = {});

// Returns true if `content` contains a NUL byte within its first
// `max_bytes` bytes (default 8 KB), matching the standard binary-file sniff.
bool is_binary_content(std::string_view content, size_t max_bytes = 8192);

}  // namespace zedit::core

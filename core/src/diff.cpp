#include "zedit/core/diff.hpp"

#include <algorithm>
#include <chrono>
#include <string_view>
#include <unordered_map>

namespace zedit::core {

namespace {

std::string_view strip_trailing_cr(std::string_view s) {
  if (!s.empty() && s.back() == '\r') {
    s.remove_suffix(1);
  }
  return s;
}

// Myers' O((N+M)·D) diff, linear-space "middle snake" form (the bisect
// used by diff-match-patch), over lines interned to integers. The common
// prefix and suffix are trimmed at every level first, so the usual case --
// a few edited lines in a big file -- costs little more than one pass.
class MyersDiff {
 public:
  MyersDiff(std::vector<int> a, std::vector<int> b, DiffResult& out,
            std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt,
            size_t max_steps = 0)
      : a_(std::move(a)),
        b_(std::move(b)),
        out_(out),
        deadline_(deadline),
        max_steps_(max_steps) {}

  bool run() {
    diff(0, static_cast<int>(a_.size()), 0, static_cast<int>(b_.size()));
    return !timed_out_;
  }

 private:
  std::vector<int> a_;
  std::vector<int> b_;
  DiffResult& out_;
  std::optional<std::chrono::steady_clock::time_point> deadline_;
  size_t max_steps_ = 0;
  size_t steps_ = 0;
  bool timed_out_ = false;

  bool check_budget() {
    if (timed_out_) return false;
    ++steps_;
    if (max_steps_ > 0 && steps_ > max_steps_) {
      timed_out_ = true;
      return false;
    }
    if (deadline_.has_value() && (steps_ & 0xFFu) == 0u) {
      if (std::chrono::steady_clock::now() >= *deadline_) {
        timed_out_ = true;
        return false;
      }
    }
    return true;
  }

  void match(int i, int j) {
    out_.left[static_cast<size_t>(i)] = DiffLineStatus::Unchanged;
    out_.right[static_cast<size_t>(j)] = DiffLineStatus::Unchanged;
  }

  void diff(int a_lo, int a_hi, int b_lo, int b_hi) {
    if (timed_out_) return;
    while (a_lo < a_hi && b_lo < b_hi && a_.data()[a_lo] == b_.data()[b_lo]) {
      match(a_lo++, b_lo++);
    }
    while (a_lo < a_hi && b_lo < b_hi && a_.data()[a_hi - 1] == b_.data()[b_hi - 1]) {
      match(--a_hi, --b_hi);
    }
    if (a_lo == a_hi || b_lo == b_hi) {
      return;  // pure insertion or deletion: already marked Added/Removed
    }
    int x = 0;
    int y = 0;
    if (!bisect(a_lo, a_hi, b_lo, b_hi, x, y)) {
      return;  // nothing in common, or budget exceeded
    }
    if (timed_out_) return;
    diff(a_lo, a_lo + x, b_lo, b_lo + y);
    diff(a_lo + x, a_hi, b_lo + y, b_hi);
  }

  // Finds a point on an optimal path through a[a_lo,a_hi) × b[b_lo,b_hi)
  // where the forward and reverse searches meet. Returns false if the
  // ranges share nothing or the budget is exceeded.
  bool bisect(int a_lo, int a_hi, int b_lo, int b_hi, int& split_x, int& split_y) {
    const int n = a_hi - a_lo;
    const int m = b_hi - b_lo;
    const int* A = a_.data() + a_lo;
    const int* B = b_.data() + b_lo;
    const int max_d = (n + m + 1) / 2;
    const int v_offset = max_d;
    const int v_length = 2 * max_d + 2;
    std::vector<int> v1(static_cast<size_t>(v_length), -1);
    std::vector<int> v2(static_cast<size_t>(v_length), -1);
    v1[static_cast<size_t>(v_offset + 1)] = 0;
    v2[static_cast<size_t>(v_offset + 1)] = 0;
    const int delta = n - m;
    const bool front = (delta % 2) != 0;
    int k1start = 0, k1end = 0, k2start = 0, k2end = 0;
    auto at = [](std::vector<int>& v, int i) -> int& { return v[static_cast<size_t>(i)]; };

    for (int d = 0; d < max_d; ++d) {
      if (!check_budget()) return false;
      for (int k1 = -d + k1start; k1 <= d - k1end; k1 += 2) {
        const int k1_offset = v_offset + k1;
        int x1;
        if (k1 == -d || (k1 != d && at(v1, k1_offset - 1) < at(v1, k1_offset + 1))) {
          x1 = at(v1, k1_offset + 1);
        } else {
          x1 = at(v1, k1_offset - 1) + 1;
        }
        int y1 = x1 - k1;
        while (x1 < n && y1 < m && A[x1] == B[y1]) {
          ++x1;
          ++y1;
        }
        at(v1, k1_offset) = x1;
        if (x1 > n) {
          k1end += 2;
        } else if (y1 > m) {
          k1start += 2;
        } else if (front) {
          const int k2_offset = v_offset + delta - k1;
          if (k2_offset >= 0 && k2_offset < v_length && at(v2, k2_offset) != -1) {
            const int x2 = n - at(v2, k2_offset);
            if (x1 >= x2) {
              split_x = x1;
              split_y = y1;
              return true;
            }
          }
        }
      }
      for (int k2 = -d + k2start; k2 <= d - k2end; k2 += 2) {
        const int k2_offset = v_offset + k2;
        int x2;
        if (k2 == -d || (k2 != d && at(v2, k2_offset - 1) < at(v2, k2_offset + 1))) {
          x2 = at(v2, k2_offset + 1);
        } else {
          x2 = at(v2, k2_offset - 1) + 1;
        }
        int y2 = x2 - k2;
        while (x2 < n && y2 < m && A[n - x2 - 1] == B[m - y2 - 1]) {
          ++x2;
          ++y2;
        }
        at(v2, k2_offset) = x2;
        if (x2 > n) {
          k2end += 2;
        } else if (y2 > m) {
          k2start += 2;
        } else if (!front) {
          const int k1_offset = v_offset + delta - k2;
          if (k1_offset >= 0 && k1_offset < v_length && at(v1, k1_offset) != -1) {
            const int x1 = at(v1, k1_offset);
            const int y1 = v_offset + x1 - k1_offset;
            if (x1 >= n - x2) {
              split_x = x1;
              split_y = y1;
              return true;
            }
          }
        }
      }
    }
    return false;
  }
};

DiffResult run_diff_internal(const std::vector<std::string>& left,
                             const std::vector<std::string>& right, bool ignore_trailing_cr,
                             std::optional<std::chrono::steady_clock::time_point> deadline,
                             size_t max_steps, bool& timed_out) {
  DiffResult result;
  result.left.assign(left.size(), DiffLineStatus::Removed);
  result.right.assign(right.size(), DiffLineStatus::Added);

  // Intern lines so the inner loops compare ints, not strings.
  std::unordered_map<std::string_view, int> ids;
  ids.reserve(left.size() + right.size());
  auto intern = [&](const std::vector<std::string>& lines) {
    std::vector<int> out;
    out.reserve(lines.size());
    for (const std::string& line : lines) {
      std::string_view key = ignore_trailing_cr ? strip_trailing_cr(line) : std::string_view(line);
      out.push_back(ids.emplace(key, static_cast<int>(ids.size())).first->second);
    }
    return out;
  };
  std::vector<int> a = intern(left);
  std::vector<int> b = intern(right);
  MyersDiff solver(std::move(a), std::move(b), result, deadline, max_steps);
  timed_out = !solver.run();
  return result;
}

}  // namespace

DiffResult diff_lines(const std::vector<std::string>& left, const std::vector<std::string>& right) {
  bool timed_out = false;
  return run_diff_internal(left, right, /*ignore_trailing_cr=*/false, std::nullopt, 0, timed_out);
}

AlignedDiff compute_aligned_diff(const std::vector<std::string>& left,
                                 const std::vector<std::string>& right,
                                 const DiffOptions& options) {
  AlignedDiff aligned;
  std::optional<std::chrono::steady_clock::time_point> deadline;
  if (options.time_budget.count() > 0) {
    deadline = std::chrono::steady_clock::now() + options.time_budget;
  }

  bool timed_out = false;
  DiffResult raw = run_diff_internal(left, right, options.ignore_trailing_cr, deadline,
                                     options.max_steps, timed_out);
  if (timed_out) {
    aligned.timed_out = true;
    return aligned;
  }

  aligned.left_line_to_row.assign(left.size(), 0);
  aligned.right_line_to_row.assign(right.size(), 0);
  aligned.rows.reserve(std::max(left.size(), right.size()));

  size_t i = 0;
  size_t j = 0;
  while (i < left.size() || j < right.size()) {
    if (i < left.size() && j < right.size() &&
        raw.left[i] == DiffLineStatus::Unchanged &&
        raw.right[j] == DiffLineStatus::Unchanged) {
      size_t row_idx = aligned.rows.size();
      aligned.left_line_to_row[i] = row_idx;
      aligned.right_line_to_row[j] = row_idx;
      aligned.rows.push_back(AlignedDiffRow{
          i, j, DiffLineStatus::Unchanged, DiffLineStatus::Unchanged});
      ++i;
      ++j;
      continue;
    }

    size_t r_start = i;
    while (i < left.size() && raw.left[i] == DiffLineStatus::Removed) {
      ++i;
    }
    size_t a_start = j;
    while (j < right.size() && raw.right[j] == DiffLineStatus::Added) {
      ++j;
    }

    size_t r_cnt = i - r_start;
    size_t a_cnt = j - a_start;
    size_t pair_cnt = std::max(r_cnt, a_cnt);

    DiffHunk hunk;
    hunk.start_row = aligned.rows.size();
    if (r_cnt > 0) {
      hunk.left_start_line = r_start;
    } else if (r_start < left.size()) {
      hunk.left_start_line = r_start;
    } else if (!left.empty()) {
      hunk.left_start_line = left.size() - 1;
    }
    if (a_cnt > 0) {
      hunk.right_start_line = a_start;
    } else if (a_start < right.size()) {
      hunk.right_start_line = a_start;
    } else if (!right.empty()) {
      hunk.right_start_line = right.size() - 1;
    }

    for (size_t k = 0; k < pair_cnt; ++k) {
      size_t row_idx = aligned.rows.size();
      AlignedDiffRow row;
      if (k < r_cnt) {
        row.left_line = r_start + k;
        row.left_status = DiffLineStatus::Removed;
        aligned.left_line_to_row[r_start + k] = row_idx;
      }
      if (k < a_cnt) {
        row.right_line = a_start + k;
        row.right_status = DiffLineStatus::Added;
        aligned.right_line_to_row[a_start + k] = row_idx;
      }
      aligned.rows.push_back(row);
    }

    hunk.end_row = aligned.rows.size();
    if (hunk.end_row > hunk.start_row) {
      aligned.hunks.push_back(hunk);
    }
  }

  return aligned;
}

bool is_binary_content(std::string_view content, size_t max_bytes) {
  size_t limit = std::min(content.size(), max_bytes);
  return content.substr(0, limit).find('\0') != std::string_view::npos;
}

}  // namespace zedit::core

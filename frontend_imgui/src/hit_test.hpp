#pragma once

#include <cstddef>
#include <string_view>

#include "zedit/core/utf8.hpp"

namespace zedit::frontend {

// Which column boundary within `row_text` is closest to pixel offset `rel_x`,
// where `x_at(n)` is the pixel offset of byte column n (col_offset_x in the
// renderer). Only code point boundaries are candidates, so a click on "é" or
// "😀" never lands the cursor inside its bytes. Returns a byte column.
// Header-only and font-agnostic so tests can pass a fake measurement.
template <class XAt>
size_t col_for_x(std::string_view row_text, float rel_x, XAt&& x_at) {
  size_t prev_col = 0;
  float prev_x = 0.0f;
  while (prev_col < row_text.size()) {
    size_t col = zedit::core::utf8_next(row_text, prev_col);
    float x = x_at(col);
    if (x >= rel_x) {
      return (rel_x - prev_x <= x - rel_x) ? prev_col : col;
    }
    prev_col = col;
    prev_x = x;
  }
  return row_text.size();
}

// The last column a click may put a Normal-mode (block) cursor on: the start
// of the row's last character, or 0 for an empty row. Insert mode may also
// sit at row_text.size().
inline size_t last_char_col(std::string_view row_text) {
  return zedit::core::utf8_prev(row_text, row_text.size());
}

}  // namespace zedit::frontend

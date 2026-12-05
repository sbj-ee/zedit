#include "zedit/core/word_wrap.hpp"

#include "zedit/core/utf8.hpp"

namespace zedit::core {

namespace {

// Byte offset `max_chars` characters (code points) past `pos`, or
// line.size() if the line ends first. Always on a code point boundary.
size_t advance_chars(std::string_view line, size_t pos, size_t max_chars) {
  for (size_t n = 0; n < max_chars && pos < line.size(); ++n) {
    pos = utf8_next(line, pos);
  }
  return pos;
}

}  // namespace

std::vector<WrapSegment> wrap_line(std::string_view line, size_t max_chars) {
  std::vector<WrapSegment> segments;
  if (max_chars == 0) {
    segments.push_back(WrapSegment{0, line.size()});
    return segments;
  }

  // max_chars is a width in screen columns, so it counts characters, not
  // bytes; every break lands between two code points.
  size_t pos = 0;
  while (true) {
    size_t limit = advance_chars(line, pos, max_chars);
    if (limit >= line.size()) {
      segments.push_back(WrapSegment{pos, line.size()});
      break;
    }
    // A space is one byte and never part of a multibyte sequence, so
    // breaking at it is always on a boundary.
    size_t break_at = line.rfind(' ', limit - 1);
    if (break_at == std::string_view::npos || break_at < pos) {
      // No space within this segment's own window -- hard break.
      // max_chars >= 1, so limit > pos and the loop always advances.
      segments.push_back(WrapSegment{pos, limit});
      pos = limit;
    } else {
      segments.push_back(WrapSegment{pos, break_at});
      pos = break_at + 1;  // skip the space itself
    }
  }
  return segments;
}

}  // namespace zedit::core

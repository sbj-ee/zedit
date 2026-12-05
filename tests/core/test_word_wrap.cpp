#include <catch2/catch_test_macros.hpp>

#include <string>

#include "zedit/core/word_wrap.hpp"

using zedit::core::wrap_line;
using zedit::core::WrapSegment;

TEST_CASE("wrap_line returns one segment when the line already fits", "[word-wrap]") {
  auto segs = wrap_line("hello", 10);
  REQUIRE(segs.size() == 1);
  REQUIRE(segs[0].start == 0);
  REQUIRE(segs[0].end == 5);
}

TEST_CASE("wrap_line returns one segment for a line exactly max_chars long", "[word-wrap]") {
  auto segs = wrap_line("0123456789", 10);
  REQUIRE(segs.size() == 1);
  REQUIRE(segs[0].end == 10);
}

TEST_CASE("wrap_line returns one empty segment for an empty line", "[word-wrap]") {
  auto segs = wrap_line("", 10);
  REQUIRE(segs.size() == 1);
  REQUIRE(segs[0].start == 0);
  REQUIRE(segs[0].end == 0);
}

TEST_CASE("wrap_line breaks at the last space before the limit", "[word-wrap]") {
  // "the quick brown fox" with max_chars=10:
  //   "the quick " is 10 chars -- break before "quick"'s trailing space,
  //   i.e. segment 0 is "the quick" (9 chars, space consumed).
  auto segs = wrap_line("the quick brown fox", 10);
  REQUIRE(segs.size() == 2);
  REQUIRE(segs[0].start == 0);
  REQUIRE(segs[0].end == 9);  // "the quick", space at index 9 consumed
  REQUIRE(segs[1].start == 10);
  REQUIRE(segs[1].end == 19);  // "brown fox"
}

TEST_CASE("wrap_line hard-breaks a run with no space", "[word-wrap]") {
  auto segs = wrap_line("aaaaaaaaaaaaaaaaaaaa", 8);  // 20 a's, no spaces
  REQUIRE(segs.size() == 3);
  REQUIRE(segs[0].end - segs[0].start == 8);
  REQUIRE(segs[1].end - segs[1].start == 8);
  REQUIRE(segs[2].end - segs[2].start == 4);
}

TEST_CASE("wrap_line with max_chars 0 returns the whole line unsplit", "[word-wrap]") {
  auto segs = wrap_line("hello world", 0);
  REQUIRE(segs.size() == 1);
  REQUIRE(segs[0].end == 11);
}

TEST_CASE("wrap_line segments reconstruct the original line (minus consumed spaces)",
          "[word-wrap]") {
  std::string_view line = "one two three four five six seven";
  auto segs = wrap_line(line, 12);
  std::string rebuilt;
  for (size_t i = 0; i < segs.size(); ++i) {
    rebuilt += std::string(line.substr(segs[i].start, segs[i].end - segs[i].start));
    if (i + 1 < segs.size()) {
      rebuilt += ' ';
    }
  }
  REQUIRE(rebuilt == line);
}

// Multibyte text: max_chars is a count of characters (screen columns), and a
// break never lands inside a UTF-8 sequence. "é" is 2 bytes, "😀" is 4.
TEST_CASE("wrap_line hard-breaks multibyte text between characters", "[word-wrap][utf8]") {
  const std::string e = "\xC3\xA9";
  std::string line;
  for (int i = 0; i < 10; ++i) line += e;  // 10 characters, 20 bytes, no spaces
  auto segs = wrap_line(line, 4);
  REQUIRE(segs.size() == 3);  // 4 + 4 + 2 characters
  REQUIRE(segs[0].start == 0);
  REQUIRE(segs[0].end == 8);
  REQUIRE(segs[1].start == 8);
  REQUIRE(segs[1].end == 16);
  REQUIRE(segs[2].start == 16);
  REQUIRE(segs[2].end == 20);
}

TEST_CASE("wrap_line counts characters, not bytes, against max_chars", "[word-wrap][utf8]") {
  const std::string smile = "\xF0\x9F\x98\x80";
  // 5 characters (20 bytes) fit in 5 columns: one segment.
  std::string line;
  for (int i = 0; i < 5; ++i) line += smile;
  auto segs = wrap_line(line, 5);
  REQUIRE(segs.size() == 1);
  REQUIRE(segs[0].end == 20);
}

TEST_CASE("wrap_line soft-breaks at a space after multibyte text", "[word-wrap][utf8]") {
  // "café crème" with max_chars 7: "café" (5 bytes) / "crème" (6 bytes).
  const std::string line = "caf\xC3\xA9 cr\xC3\xA8me";
  auto segs = wrap_line(line, 7);
  REQUIRE(segs.size() == 2);
  REQUIRE(segs[0].start == 0);
  REQUIRE(segs[0].end == 5);
  REQUIRE(segs[1].start == 6);
  REQUIRE(segs[1].end == line.size());
}

TEST_CASE("wrap_line never splits a character, at any width", "[word-wrap][utf8]") {
  const std::string line = "a\xC3\xA9\xF0\x9F\x98\x80 b\xE2\x82\xAC\xF0\x9F\x98\x80\xF0\x9F\x98\x80" "c d";
  for (size_t w = 1; w <= 12; ++w) {
    size_t prev_end = 0;
    for (const auto& seg : wrap_line(line, w)) {
      REQUIRE(seg.start >= prev_end);
      // >=, not >: a row that would start on a space is an empty segment
      // (the space is consumed), as it always has been for ASCII.
      REQUIRE(seg.end >= seg.start);
      // Both ends sit on a code point boundary (not a continuation byte).
      if (seg.start < line.size()) REQUIRE((static_cast<unsigned char>(line[seg.start]) & 0xC0) != 0x80);
      if (seg.end < line.size()) REQUIRE((static_cast<unsigned char>(line[seg.end]) & 0xC0) != 0x80);
      prev_end = seg.end;
    }
    REQUIRE(prev_end == line.size());
  }
}

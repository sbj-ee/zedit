#include <catch2/catch_test_macros.hpp>

#include <string>

#include "hit_test.hpp"

// Mouse hit-testing (frontend_imgui/src/hit_test.hpp) with a fake monospace
// font: every character, whatever its byte length, is 10 px wide.

namespace {

using zedit::frontend::col_for_x;
using zedit::frontend::last_char_col;

const std::string kE = "\xC3\xA9";              // 2 bytes
const std::string kSmile = "\xF0\x9F\x98\x80";  // 4 bytes

// Pixel x of byte column n: 10 px per code point before it.
auto fake_x_at(const std::string& text) {
  return [&text](size_t n) {
    float x = 0.0f;
    for (size_t i = 0; i < n && i < text.size();) {
      i = zedit::core::utf8_next(text, i);
      x += 10.0f;
    }
    return x;
  };
}

size_t click(const std::string& text, float x) { return col_for_x(text, x, fake_x_at(text)); }

}  // namespace

TEST_CASE("clicks pick the nearest boundary in ASCII text", "[hit-test]") {
  const std::string text = "abc";
  REQUIRE(click(text, 0.0f) == 0);
  REQUIRE(click(text, 4.0f) == 0);
  REQUIRE(click(text, 6.0f) == 1);
  REQUIRE(click(text, 25.0f) == 2);
  REQUIRE(click(text, 100.0f) == 3);  // past the end
}

TEST_CASE("clicks never land inside a multibyte character", "[hit-test][utf8]") {
  // "a" "é" "😀" "b": byte columns 0, 1, 3, 7, 8 at x = 0, 10, 20, 30, 40.
  const std::string text = "a" + kE + kSmile + "b";
  REQUIRE(click(text, 11.0f) == 1);  // on "é", left half
  REQUIRE(click(text, 16.0f) == 3);  // right half of "é": the boundary after it
  REQUIRE(click(text, 21.0f) == 3);  // on "😀"
  REQUIRE(click(text, 29.0f) == 7);
  REQUIRE(click(text, 36.0f) == 8);
  for (float x = 0.0f; x <= 50.0f; x += 0.5f) {
    size_t col = click(text, x);
    REQUIRE((col == 0 || col == 1 || col == 3 || col == 7 || col == 8));
  }
}

TEST_CASE("the last column for a block cursor is the last character's start", "[hit-test][utf8]") {
  REQUIRE(last_char_col("") == 0);
  REQUIRE(last_char_col("abc") == 2);
  REQUIRE(last_char_col("a" + kE) == 1);
  REQUIRE(last_char_col("a" + kSmile) == 1);
}

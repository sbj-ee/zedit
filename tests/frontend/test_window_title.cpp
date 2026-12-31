// The OS window title shows the app version and the current file (1.13.2).
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "window_title.hpp"
#include "zedit/core/version.hpp"

using zedit::frontend::format_window_title;

TEST_CASE("window title: version, file name and unsaved marker", "[window_title]") {
  const std::string version = zedit::core::version_string();
  const std::string prefix = "zedit " + version + " \xE2\x80\x94 ";

  SECTION("clean named buffer") {
    CHECK(format_window_title(version, "notes.txt", false) == prefix + "notes.txt");
  }
  SECTION("dirty named buffer keeps the [+] marker") {
    CHECK(format_window_title(version, "notes.txt", true) == prefix + "notes.txt [+]");
  }
  SECTION("a path shows only its file name") {
    CHECK(format_window_title(version, "some/dir/notes.txt", false) == prefix + "notes.txt");
    CHECK(format_window_title(version, "/abs/dir/notes.txt", true) == prefix + "notes.txt [+]");
  }
  SECTION("unnamed buffer uses [No Name]") {
    CHECK(format_window_title(version, "", false) == prefix + "[No Name]");
    CHECK(format_window_title(version, "", true) == prefix + "[No Name] [+]");
  }
  SECTION("the version is the project's version") {
    const std::string title = format_window_title(version, "a.txt", false);
    CHECK(title.rfind("zedit " + version + " ", 0) == 0);
    CHECK(version == std::to_string(zedit::core::kVersionMajor) + "." +
                         std::to_string(zedit::core::kVersionMinor) + "." +
                         std::to_string(zedit::core::kVersionPatch));
  }
}

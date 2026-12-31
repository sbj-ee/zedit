#include "window_title.hpp"

namespace zedit::frontend {

std::string format_window_title(std::string_view version, std::string_view filename, bool dirty) {
  std::string name;
  if (filename.empty()) {
    name = "[No Name]";
  } else {
    const size_t slash = filename.find_last_of("/\\");
    name = std::string(slash == std::string_view::npos ? filename : filename.substr(slash + 1));
    if (name.empty()) {
      // A path ending in a separator: show it as given rather than nothing.
      name = std::string(filename);
    }
  }
  std::string title = "zedit ";
  title += version;
  title += " \xE2\x80\x94 ";  // em dash, as in zledger's title
  title += name;
  if (dirty) {
    title += " [+]";
  }
  return title;
}

}  // namespace zedit::frontend

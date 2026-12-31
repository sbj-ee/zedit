#include "dialog_directory.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace zedit::frontend {

namespace fs = std::filesystem;

namespace {

bool is_existing_directory(const fs::path& dir) {
  if (dir.empty()) {
    return false;
  }
  std::error_code ec;
  return fs::is_directory(dir, ec) && !ec;
}

fs::path canonical_or_self(const fs::path& dir) {
  std::error_code ec;
  fs::path canonical = fs::canonical(dir, ec);
  return ec ? dir : canonical;
}

// Absolute, lexically normalized path, so "./a.txt", "a.txt" and the
// absolute spelling of the same file compare equal across frames.
std::string normalized_key(const std::string& path) {
  std::error_code ec;
  fs::path abs = fs::absolute(path, ec);
  if (ec) {
    return path;
  }
  return abs.lexically_normal().string();
}

}  // namespace

std::string choose_dialog_directory(const std::string& buffer_path,
                                   const std::string& last_opened_dir,
                                   const std::string& start_dir) {
  if (!buffer_path.empty()) {
    std::error_code ec;
    fs::path abs = fs::absolute(buffer_path, ec);
    fs::path dir = (ec ? fs::path(buffer_path) : abs).parent_path();
    if (is_existing_directory(dir)) {
      return canonical_or_self(dir).string();
    }
  }
  if (is_existing_directory(last_opened_dir)) {
    return canonical_or_self(last_opened_dir).string();
  }
  fs::path start(start_dir);
  return is_existing_directory(start) ? canonical_or_self(start).string() : start_dir;
}

void DialogDirectoryMemory::note_opened(const std::string& path) {
  if (path.empty()) {
    return;
  }
  std::error_code ec;
  fs::path abs = fs::absolute(path, ec);
  fs::path dir = (ec ? fs::path(path) : abs).parent_path();
  if (is_existing_directory(dir)) {
    last_opened_dir_ = canonical_or_self(dir).string();
  }
}

void DialogDirectoryMemory::observe(const std::vector<std::string>& open_paths) {
  std::vector<std::string> current;
  for (const std::string& path : open_paths) {
    if (!path.empty()) {
      current.push_back(normalized_key(path));
    }
  }
  for (const std::string& path : current) {
    if (std::find(previous_paths_.begin(), previous_paths_.end(), path) == previous_paths_.end()) {
      note_opened(path);
    }
  }
  previous_paths_ = std::move(current);
}

void DialogDirectoryMemory::observe(const zedit::core::Editor& ed) {
  std::vector<std::string> paths;
  paths.reserve(ed.buffer_count());
  for (size_t i = 0; i < ed.buffer_count(); ++i) {
    paths.push_back(ed.buffer_filename(i));
  }
  observe(paths);
}

DialogDirectoryMemory& dialog_directory_memory() {
  static DialogDirectoryMemory memory;
  return memory;
}

}  // namespace zedit::frontend

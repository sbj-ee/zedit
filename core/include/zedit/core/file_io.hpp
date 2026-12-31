#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace zedit::core {

class FileIoError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Something exists at the path but its contents can't be loaded (no read
// permission, a directory, an I/O error, too large). Deliberately a
// *subclass* of FileIoError, but callers that treat "no such file" as
// "start a blank new file" (Editor::open_buffer, main.cpp's make_editor --
// matching vim's ":e newfile.txt") must catch this one first and handle it
// separately: an empty buffer carrying the real file's name would replace
// that file with nothing on the next save.
class FileUnreadableError : public FileIoError {
 public:
  using FileIoError::FileIoError;
};

// A file that is readable, but too big to safely load into an in-memory
// piece table.
class FileTooLargeError : public FileUnreadableError {
 public:
  using FileUnreadableError::FileUnreadableError;
};

// Editor::save() declined to overwrite a file that something else changed
// after it was opened or last saved.
class FileChangedOnDiskError : public FileIoError {
 public:
  using FileIoError::FileIoError;
};

// Generous on purpose (the user just wants a backstop, not a tight
// limit) -- large enough that no legitimate text/code file should ever
// hit it, small enough to protect against accidentally opening something
// that was never meant to be loaded whole into memory (a multi-gigabyte
// log file, a binary, etc).
inline constexpr uintmax_t kMaxFileSizeBytes = 256ULL * 1024 * 1024;  // 256 MB

// Throws FileTooLargeError if `size` exceeds kMaxFileSizeBytes. Exposed
// separately from read_file() so tests can exercise the limit logic
// without needing to actually create a 256MB+ file on disk.
void check_file_size_or_throw(uintmax_t size, const std::string& path);

// Throws FileUnreadableError if something exists at `path` but can't be
// loaded, or a plain FileIoError if nothing exists there.
std::string read_file(const std::string& path);
// Saves atomically: writes a temp file beside the target, fsyncs it, then
// renames it over the target, so a failed write (full disk, I/O error)
// throws FileIoError and leaves the original file untouched. Keeps the
// original's permissions, and writes through a symlink to the file it
// points at. Devices/FIFOs, and files in a directory zedit can't create
// files in, are written in place, still with every write checked.
void write_file(const std::string& path, std::string_view content);

}  // namespace zedit::core

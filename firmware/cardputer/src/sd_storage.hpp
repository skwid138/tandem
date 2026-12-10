#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <sys/stat.h>
#include <sys/types.h>

#include "tandem/storage.hpp"

namespace tandem::cardputer {

// The POSIX calls SdStorage makes. A seam for the host tests, which inject
// failed and short reads and writes, failed fsync and failed close.
struct FileIo {
  int (*openRead)(const char* path);
  int (*openWrite)(const char* path);  // O_WRONLY | O_CREAT | O_TRUNC
  ssize_t (*read)(int fd, void* buf, size_t n);
  ssize_t (*write)(int fd, const void* buf, size_t n);
  int (*fsync)(int fd);
  int (*close)(int fd);
  int (*fstat)(int fd, struct stat* st);
  int (*mkdir)(const char* path, mode_t mode);
};

// The real calls.
const FileIo& posixFileIo();

// tandem::Storage on the SD card, through the ESP-IDF VFS that Arduino's SD
// library mounts (FatFs). Plain POSIX calls (through FileIo), so the host
// tests run it against a temporary directory. POSIX rather than Arduino's
// File, because File::flush() and File::close() return nothing, so a failed
// sync would go unnoticed. Paths outside the root are refused (sd_paths.hpp).
class SdStorage final : public Storage {
 public:
  // `root` is a VFS path inside the mount point, e.g. "/sd/tandem".
  explicit SdStorage(std::string root, const FileIo& io = posixFileIo()) : root_(std::move(root)), io_(io) {}

  // The adapter's own ceiling for any read: the heap has roughly 250-300 KB
  // free after the frame [HW: measure]. The content format's limits are
  // lower (adventure.toml 8 KB, role files 24 KB).
  static constexpr std::size_t kMaxFileBytes = 64 * 1024;

  // The outcome of a size-limited read. It mirrors tandem::ReadResult in the
  // reviewed Storage contract, which the engine has not adopted yet: once it
  // has, read(path, maxBytes) is readLimited() and this struct goes.
  struct Read {
    enum class Status { Ok, Missing, TooLarge, Failed };
    Status status = Status::Failed;
    std::string data;
  };

  // Checks the size with fstat() before reading anything, so an oversized
  // file never costs RAM.
  Read readLimited(const std::string& path, std::size_t maxBytes) const;

  std::optional<std::string> read(const std::string& path) override;

  // Truncates and rewrites the file, then fsync()s and closes it, checking
  // every step: true only once FatFs has written the data and the directory
  // entry and the card has finished (f_sync, then f_close). No atomicity:
  // see docs/research/embedded-platform.md (FAT persistence semantics).
  bool write(const std::string& path, const std::string& data) override;

  const std::string& root() const { return root_; }

 private:
  std::string root_;
  const FileIo& io_;
};

}  // namespace tandem::cardputer

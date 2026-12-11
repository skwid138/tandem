#pragma once

#include <cstddef>
#include <dirent.h>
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
  // For listDirectories().
  DIR* (*openDir)(const char* path);
  struct dirent* (*readDir)(DIR* dir);
  int (*closeDir)(DIR* dir);
  int (*stat)(const char* path, struct stat* st);
};

// The real calls.
const FileIo& posixFileIo();

// The SD card's mount, shared by every SdStorage on it: the content and the
// saves are two roots on one card, so a remount through either is a remount
// for both. The firmware's implementation drives Arduino's SD library; the
// host tests use a fake.
class SdCard {
 public:
  virtual ~SdCard() = default;
  // True while the card's file system is mounted at the storage's mount point.
  virtual bool mounted() const = 0;
  // Unmounts the card if it is mounted and mounts it again, never formatting
  // it. True if it is mounted afterwards. Reads the card's boot sector;
  // writes nothing.
  virtual bool remount() = 0;
};

// tandem::Storage on the SD card, through the ESP-IDF VFS that Arduino's SD
// library mounts (FatFs). Plain POSIX calls (through FileIo), so the host
// tests run it against a temporary directory. POSIX rather than Arduino's
// File, because File::flush() and File::close() return nothing, so a failed
// sync would go unnoticed. Paths outside the root are refused (sd_paths.hpp).
class SdStorage final : public Storage {
 public:
  // `mount` is a directory that exists (the VFS mount point, e.g. "/sd");
  // `root` is this storage's directory below it, e.g. "tandem/saves", or
  // empty for the mount point itself.
  SdStorage(SdCard& card, std::string mount, std::string root, const FileIo& io = posixFileIo())
      : card_(card), mount_(std::move(mount)), rootRel_(std::move(root)),
        root_(rootRel_.empty() ? mount_ : mount_ + "/" + rootRel_), io_(io) {}

  // The adapter's own ceiling for any read, whatever the caller asks. The
  // content format's limits are lower (adventure.toml 8 KB, role files
  // 24 KB, saves smaller still); the heap has roughly 230-280 KB free after
  // the frame [I; HW: measure].
  static constexpr std::size_t kMaxFileBytes = 64 * 1024;

  // The whole file if it is at most `maxBytes` (and kMaxFileBytes) long.
  // The size is checked with fstat() before anything is read, so an
  // oversized file never costs RAM. Missing means the file or a directory on
  // its path doesn't exist (FatFs reports both as ENOENT); every other
  // failure, including a path outside the root and a card that isn't
  // mounted, is Failed.
  ReadResult read(const std::string& path, std::size_t maxBytes) override;

  // Truncates and rewrites the file, then fsync()s and closes it, checking
  // every step (false at once if the card isn't mounted): true only once FatFs has written the data and the directory
  // entry and the card has finished (f_sync, then f_close). No atomicity:
  // see docs/research/embedded-platform.md (FAT persistence semantics).
  bool write(const std::string& path, const std::string& data) override;

  // The directories directly inside `path` ("" is this storage's root), for
  // the adventure library. Each entry is judged by stat(), not by readdir's
  // d_type. Stops reading at the first directory past `maxEntries`: TooMany,
  // with no names. Missing if the directory doesn't exist (ENOENT); Failed
  // for a path outside the root, a file, a card that isn't mounted, or any
  // error while listing, never a partial list.
  ListResult listDirectories(const std::string& path, std::size_t maxEntries) override;

  // Remounts the shared card (SdCard::remount): a card pulled and put back
  // leaves a stale mount. Touches no file. False while the card can't be
  // mounted; reads and writes then refuse until a refresh succeeds.
  bool refresh() override;

  const std::string& root() const { return root_; }

 private:
  // `path` relative to the mount point, or nullopt if the root or the path
  // would leave it.
  std::optional<std::string> belowMount(const std::string& path) const;

  SdCard& card_;
  std::string mount_;
  std::string rootRel_;
  std::string root_;
  const FileIo& io_;
};

}  // namespace tandem::cardputer

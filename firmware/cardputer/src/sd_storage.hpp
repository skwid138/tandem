#pragma once

#include <cstddef>
#include <string>

#include "tandem/storage.hpp"

namespace tandem::cardputer {

// tandem::Storage on the SD card, through the ESP-IDF VFS that Arduino's SD
// library mounts (FatFs). POSIX calls instead of Arduino's File, because
// File::flush() and File::close() return nothing, so a failed sync would go
// unnoticed. Paths outside the root are refused (sd_paths.hpp).
class SdStorage final : public Storage {
 public:
  // `root` is a VFS path inside the mount point, e.g. "/sd/tandem".
  explicit SdStorage(std::string root) : root_(std::move(root)) {}

  // Files above this size are refused rather than read into the heap, which
  // has roughly 200-300 KB free [HW: measure]. Content files are a few KB.
  static constexpr std::size_t kMaxFileBytes = 64 * 1024;

  std::optional<std::string> read(const std::string& path) override;

  // Truncates and rewrites the file, then fsync()s and closes it, checking
  // every step. No atomicity: see docs/research/embedded-platform.md (FAT).
  bool write(const std::string& path, const std::string& data) override;

  const std::string& root() const { return root_; }

 private:
  std::string root_;
};

}  // namespace tandem::cardputer

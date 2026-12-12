#pragma once

#include <filesystem>

#include "tandem/storage.hpp"

namespace tandem::host {

// Storage rooted at a host directory, with POSIX calls so that the contract's
// promises hold:
// - Paths are relative to the root. An absolute path, a ".." component or a
//   NUL byte is refused, and so is a symlink anywhere below the root: every
//   component is opened with O_NOFOLLOW. A content file can't make the game
//   read or write elsewhere on the host. (The root itself may be a symlink;
//   the platform chose it.)
// - read() checks the size with fstat before reading anything.
// - write() returns true only after fsync of the file and its directory.
class HostStorage final : public Storage {
 public:
  explicit HostStorage(std::filesystem::path root);

  ReadResult read(const std::string& path, std::size_t maxBytes) override;
  bool write(const std::string& path, const std::string& data) override;
  // Symlinks are never listed, and a path through one is refused.
  ListResult listDirectories(const std::string& path, std::size_t maxEntries) override;

  const std::filesystem::path& root() const { return root_; }

 private:
  std::filesystem::path root_;
};

}  // namespace tandem::host

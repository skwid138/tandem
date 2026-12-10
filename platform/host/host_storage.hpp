#pragma once

#include <filesystem>

#include "tandem/storage.hpp"

namespace tandem::host {

// Storage rooted at a host directory. Paths are relative to the root; an
// absolute path or one that climbs out with ".." is refused, so a content file
// can't make the game read or write elsewhere on the host.
class HostStorage final : public Storage {
 public:
  explicit HostStorage(std::filesystem::path root);

  std::optional<std::string> read(const std::string& path) override;
  bool write(const std::string& path, const std::string& data) override;

  const std::filesystem::path& root() const { return root_; }

 private:
  std::optional<std::filesystem::path> resolve(const std::string& path) const;
  std::filesystem::path root_;
};

}  // namespace tandem::host

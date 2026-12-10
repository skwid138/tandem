#pragma once

#include <optional>
#include <string>

namespace tandem {

// Byte storage for content (read) and saves (read and write). Paths use '/'
// and are relative to the backend's root: a directory on the SD card on the
// device, a host directory on the desktop. A game uses two instances, one for
// content and one for saves, which may share a root.
class Storage {
 public:
  virtual ~Storage() = default;

  // The whole file, or nullopt if it is missing or unreadable.
  virtual std::optional<std::string> read(const std::string& path) = 0;

  // Replaces the whole content of `path` with `data`, creating parent
  // directories as needed. Returns false on any failure.
  //
  // There is no atomicity guarantee: after a crash or power loss the file may
  // be missing, empty, or a mix of old and new bytes. Callers that need
  // durability must tolerate that (see docs/adr/0004-save-slots.md).
  virtual bool write(const std::string& path, const std::string& data) = 0;
};

}  // namespace tandem

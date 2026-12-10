#pragma once

#include <cstddef>
#include <string>

namespace tandem {

struct ReadResult {
  enum class Status {
    Ok,        // `data` holds the whole file
    Missing,   // no such file
    TooLarge,  // the file is bigger than the caller's limit; nothing was read
    Failed,    // the file exists but couldn't be read
  };
  Status status = Status::Failed;
  std::string data;

  bool ok() const { return status == Status::Ok; }
};

// Byte storage for content (read) and saves (read and write). Paths use '/'
// and are relative to the backend's root: a directory on the SD card on the
// device, a host directory on the desktop. A game uses two instances, one for
// content and one for saves, which may share a root. A backend refuses paths
// that would leave its root (absolute paths, "..", and on the host, symlinks).
class Storage {
 public:
  virtual ~Storage() = default;

  // The whole file if it is at most `maxBytes` long. The limit is checked
  // before reading, so an oversized or hostile file never costs RAM: on the
  // device, memory is the scarcest resource (docs/content-format.md, "Size
  // limits").
  virtual ReadResult read(const std::string& path, std::size_t maxBytes) = 0;

  // Replaces the whole content of `path` with `data`, creating parent
  // directories as needed. Returns true only once the data has been handed
  // to the medium (fsync on a host, f_sync/close on FAT), so that a later
  // write can't overtake it. Returns false on any failure.
  //
  // There is no atomicity guarantee: after a crash or power loss the file may
  // be missing, empty, or a mix of old and new bytes. Callers that need
  // durability must tolerate that (see docs/adr/0004-save-slots.md).
  virtual bool write(const std::string& path, const std::string& data) = 0;
};

}  // namespace tandem

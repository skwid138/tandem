#pragma once

#include <cstddef>
#include <string>
#include <vector>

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

struct ListResult {
  enum class Status {
    Ok,       // `names` holds every directory inside the path
    Missing,  // no such directory
    TooMany,  // more than the caller's limit; `names` is empty
    Failed,   // the path isn't a directory, or it couldn't be listed
  };
  Status status = Status::Failed;
  std::vector<std::string> names;  // in no particular order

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

  // Re-establishes access to the medium before the engine reads it again at
  // the player's request: Enter on the error screen, or
  // Game::reloadContent(). A card that was pulled and put back leaves a
  // stale mount, so on the device this remounts the SD card. The engine
  // calls it once per request, never by itself or in a loop, on the content
  // storage and then on the saves storage (unless both are one object).
  // After a save failed, it also calls it on the saves storage once before
  // the next save attempt (the player's next state-changing action), so a
  // card put back mid-game can be saved to again: the saves storage must be
  // able to remount on its own.
  // Returns false if the medium is still unavailable: the engine then reads
  // nothing and stays on its error screen. It must not create, change or
  // delete any file. The default does nothing and succeeds: a host
  // directory needs no refresh.
  virtual bool refresh() { return true; }

  // The names of the directories directly inside `path` ("" is the root):
  // not files, not "." or "..", and, where the medium has them, not
  // symlinks. More than `maxEntries` is TooMany, with no names, so a full
  // card costs no more RAM than the limit; the caller sorts. The adventure
  // library (Game::Options::library) needs it; the default lists nothing
  // (Failed), so a backend without it plays one adventure as before.
  virtual ListResult listDirectories(const std::string& path, std::size_t maxEntries) {
    (void)path;
    (void)maxEntries;
    return ListResult{};
  }
};

}  // namespace tandem

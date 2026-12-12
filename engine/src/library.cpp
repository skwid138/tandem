#include "library.hpp"

#include <algorithm>
#include <utility>

#include "content.hpp"
#include "loader.hpp"
#include "text.hpp"

namespace tandem::detail {

const LibraryEntry* Library::otherWithId(std::string_view id, std::string_view dir) const {
  for (const LibraryEntry& e : entries) {
    if (e.dir != dir && !e.id.empty() && e.id == id) {
      return &e;
    }
  }
  return nullptr;
}

int Library::find(std::string_view dir) const {
  for (std::size_t i = 0; i < entries.size(); ++i) {
    if (entries[i].dir == dir) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

Library scanLibrary(Storage& content) {
  Library library;
  ListResult listed = content.listDirectories("", kMaxLibraryEntries + kHiddenHeadroom);
  switch (listed.status) {
    case ListResult::Status::Ok:
      break;
    case ListResult::Status::Missing:
      library.status = Library::Status::Missing;
      return library;
    case ListResult::Status::TooMany:
      library.status = Library::Status::TooMany;
      return library;
    case ListResult::Status::Failed:
      library.status = Library::Status::Unreadable;
      return library;
  }
  // Hidden names (the medium's or the operating system's) aren't adventures
  // and don't count; too many of the rest is an error before anything is
  // read, never an arbitrary subset.
  listed.names.erase(std::remove_if(listed.names.begin(), listed.names.end(),
                                    [](const std::string& name) { return name.empty() || name[0] == '.'; }),
                     listed.names.end());
  if (listed.names.size() > kMaxLibraryEntries) {
    library.status = Library::Status::TooMany;
    return library;
  }
  // The medium lists in its own order; the player sees the same order on
  // every device and every visit.
  std::sort(listed.names.begin(), listed.names.end());
  library.entries.reserve(listed.names.size());
  for (std::string& name : listed.names) {
    LibraryEntry e;
    e.dir = std::move(name);
    // The loader reads adventure.toml only; the parsed roles are dropped at
    // the end of this iteration.
    Adventure adventure;
    std::string error;
    const bool loaded = loadAdventure(content, e.dir, adventure, error);
    e.id = std::move(adventure.id);  // also when the file failed after its id
    if (loaded) {
      e.title = std::move(adventure.title);
      e.state = LibraryEntry::State::Playable;
    }
    library.entries.push_back(std::move(e));
  }
  // Every directory whose id another one has is unplayable, not all but the
  // first: otherwise adding a copy could hand an adventure's saves to
  // another directory that sorts before it.
  for (LibraryEntry& e : library.entries) {
    const LibraryEntry* other = library.otherWithId(e.id, e.dir);
    if (e.playable() && other != nullptr) {
      e.state = LibraryEntry::State::DuplicateId;
      e.sameIdAs = other->dir;
    }
  }
  for (LibraryEntry& e : library.entries) {
    switch (e.state) {
      case LibraryEntry::State::Playable:
        e.label = e.title;
        break;
      case LibraryEntry::State::Broken:
        e.label = normalizeLine(e.dir + " (can't be loaded)");
        break;
      case LibraryEntry::State::DuplicateId:
        e.label = normalizeLine(e.title + " (same id as " + e.sameIdAs + ")");
        break;
    }
  }
  library.status = library.entries.empty() ? Library::Status::Empty : Library::Status::Ok;
  return library;
}

}  // namespace tandem::detail

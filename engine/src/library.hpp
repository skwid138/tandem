#pragma once

// The adventure library (docs/architecture.md, "Adventure library"): every
// adventure directory in the content storage, with only what the library
// screen shows. Scanning reads each directory's adventure.toml through the
// loader, under its size and value limits, one at a time, and nothing else:
// no role file, so the list costs no more RAM than loading one adventure.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "tandem/storage.hpp"

namespace tandem::detail {

// More directories than this is an error, not an arbitrary subset: which
// ones a listing returns first depends on the medium.
inline constexpr std::size_t kMaxLibraryEntries = 16;
// Hidden directories (the medium's or the operating system's) don't count
// toward kMaxLibraryEntries, up to this many; the listing holds at most the
// sum.
inline constexpr std::size_t kHiddenHeadroom = 8;

struct LibraryEntry {
  enum class State : std::uint8_t {
    Playable,
    Broken,       // adventure.toml is missing or doesn't load
    DuplicateId,  // another directory's adventure has the same id
  };
  std::string dir;
  // Empty when adventure.toml didn't parse or had no valid id; kept for a
  // Broken entry whose id parsed, so it still counts as a duplicate.
  std::string id;
  std::string title;  // normalized; empty when adventure.toml didn't load
  State state = State::Broken;
  std::string sameIdAs;  // DuplicateId: the first other directory with the id
  std::string label;     // the line the library screen shows, normalized

  bool playable() const { return state == State::Playable; }
};

struct Library {
  enum class Status : std::uint8_t {
    Ok,          // at least one entry, playable or not
    Empty,       // no adventure directories
    Missing,     // the content root doesn't exist
    TooMany,     // more than kMaxLibraryEntries directories
    Unreadable,  // the content root can't be listed
  };
  Status status = Status::Unreadable;
  std::vector<LibraryEntry> entries;  // by directory name, byte order

  // Another directory than `dir` whose adventure has `id`, or nullptr. Saves
  // are kept under the id (ADR-0004): if there is one, both would share them.
  const LibraryEntry* otherWithId(std::string_view id, std::string_view dir) const;
  // The entry for `dir`, or -1.
  int find(std::string_view dir) const;
};

// Lists the directories in the content storage's root, skips hidden ones
// (a name starting with '.': the medium's or the operating system's), and
// reads each one's adventure.toml.
Library scanLibrary(Storage& content);

}  // namespace tandem::detail

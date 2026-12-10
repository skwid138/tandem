#pragma once

// Saves per ADR-0004: two alternating slot files per role, each a text record
// with a sequence number and a CRC-32. Correctness relies only on "a write may
// tear", never on rename or on a write being atomic.
//
// A record, every line ending in '\n':
//
//   tandem-save 1
//   seq 12
//   adventure example
//   role archivist
//   scene reading_room
//   flags cabinet_open read_botany
//   items note
//   crc 1a2b3c4d
//
// The CRC-32 (IEEE 802.3, as in zlib) covers every byte before the "crc"
// line. Flags and items are sorted identifiers; an empty list is the bare
// key ("flags").

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "rules.hpp"
#include "tandem/storage.hpp"

namespace tandem::detail {

// A save record is a few hundred bytes; anything bigger is not one of ours,
// and reading it would only cost RAM. The encoder never writes more.
inline constexpr std::size_t kMaxSaveRecordBytes = 4096;

std::uint32_t crc32(std::string_view data);

std::string encodeSaveRecord(std::uint64_t sequence, std::string_view adventureId, std::string_view roleId,
                             const PortableState& state);

struct SaveRecord {
  std::uint64_t sequence = 0;
  PortableState state;
};

// Accepts only a complete record of the known format with a matching CRC,
// written for this adventure and role. `out` is untouched on failure.
bool decodeSaveRecord(std::string_view data, std::string_view adventureId, std::string_view roleId,
                      SaveRecord& out);

// "<adventure>/slot<n>/<role>.sav", relative to the saves storage root, which
// the platform chooses (ADR-0004). The two slots live in separate
// directories, so their FAT directory entries never share a sector: a torn
// write of one directory sector can't take both slots.
std::string slotPath(std::string_view adventureId, std::string_view roleId, int slot);

// One role's two slots.
class SaveSlots {
 public:
  enum class Found {
    Record,      // a valid record was loaded
    Nothing,     // no slot file exists: a first start
    Unreadable,  // slot files exist but none is valid: starting fresh
  };

  explicit SaveSlots(Storage& storage) : storage_(storage) {}

  // Reads both slots of this role and loads the valid one with the higher
  // sequence into `out`. Remembers which slot that is: the next save goes to
  // the other one.
  Found open(const std::string& adventureId, const std::string& roleId, PortableState& out);

  // Writes `state` to the slot that doesn't hold the newest known-good record,
  // with the next sequence number, then reads it back, decodes it and
  // compares it with what was saved. On any failure the bookkeeping stays
  // put, so a retry targets the same slot and the last good record is never
  // the one overwritten.
  bool save(const PortableState& state);

  // Discards progress: writes `fresh` to both slots, one after the other, so
  // no slot holds the old progress afterwards. A tear in either write leaves
  // a valid record (the old progress or the fresh state). Returns true once
  // the fresh state is the newest verified record: then the old progress
  // can't return, even if the second write failed.
  bool reset(const PortableState& fresh);

  // True if open() was last called for this adventure and role.
  bool isFor(const std::string& adventureId, const std::string& roleId) const;

 private:
  Storage& storage_;
  std::string adventureId_;
  std::string roleId_;
  int newestSlot_ = -1;  // -1: no valid record known
  std::uint64_t newestSequence_ = 0;
};

}  // namespace tandem::detail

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

// Whether `data` begins as a record of a later save format would: the line
// "tandem-save N", N a decimal number other than 1 without a leading zero
// (ADR-0004, amendment of 2026-12-13). Every later format must keep that
// first line, so that this engine, and every one since, keeps its records
// rather than writing over them. This engine can't check the rest of such a
// record (its CRC, its adventure or role), so it doesn't try. A file torn
// within its first line is no version's record and doesn't count.
bool isLaterSaveFormat(std::string_view data);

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
    // A slot file couldn't be read at all (an I/O failure, not bad bytes):
    // it may hold the newest progress. Starting fresh, or playing on from
    // the other slot, would soon save over it, so these slots load nothing
    // and refuse to save until an open() can read them, or the player
    // agrees to replace it (open() with a Consent).
    //
    // Also a slot holding a file this engine can't read but a later one may
    // have written: a record of a later save format (isLaterSaveFormat), or
    // a file over kMaxSaveRecordBytes, which isn't read at all (amendment
    // of 2026-12-13). Even beside a valid record: playing on from that would
    // go back silently, and its next save would write over the newer one.
    // No Consent is offered for these, and save() never writes over them;
    // restart() does, and so does a save after a Consent already applied to
    // that slot when its read failed (U4: whatever it holds by then).
    //
    // Torn or corrupt records of this format, files no version writes, and
    // records of another adventure or role are not this: they hold nothing
    // to keep.
    Unavailable,
  };

  explicit SaveSlots(Storage& storage) : storage_(storage) {}

  // What the player agreed to on "Use the save that can still be read":
  // the slot that couldn't be read, to be replaced, and the bytes of the
  // record in the other slot, to be played on from.
  struct Consent {
    int slot = -1;
    std::string readable;
  };

  // Reads both slots of this role and loads the valid one with the higher
  // sequence into `out`. Remembers which slot that is: the next save goes to
  // the other one. If a slot can't be read, it returns Found::Unavailable,
  // even beside a valid one (review round 4, R1), unless `agreed` is the
  // player's confirmed Consent and the slots are still exactly as it names
  // them: that slot still can't be read, and the other still holds those
  // very bytes (review round 5, P1). Then that record loads, and the next
  // save replaces the named slot, whatever it holds or reads as by then
  // (U4). If the slots differ in any way, it returns Found::Unavailable
  // again; if neither fails any more, it opens them as usual.
  Found open(const std::string& adventureId, const std::string& roleId, PortableState& out,
             const Consent* agreed = nullptr);

  // After Found::Unavailable: whether exactly one slot couldn't be read and
  // the other holds a valid record, and what agreeing to play on from it
  // would mean (pass it back to open()).
  bool hasReadableRecord() const { return consent_.slot >= 0; }
  const Consent& consent() const { return consent_; }

  // Writes `state` to the slot that doesn't hold the newest known-good record,
  // with the next sequence number, then reads it back, decodes it and
  // compares it with what was saved. On any failure the bookkeeping stays
  // put, so a retry targets the same slot and the last good record is never
  // the one overwritten.
  //
  // Before writing, it reads both slots again (review round 4, R2) and
  // writes nothing (Failure::Changed) unless they still hold what this game
  // knows: the newest slot exactly the record last loaded or saved, the other
  // an older record, nothing, or this game's own save that didn't verify,
  // and never a file kept as a later version's (Found::Unavailable).
  // With no record known, neither slot may hold one. This game's own writes
  // are recognised by a CRC-32 of each record written to storage since the
  // slots were opened or a save verified (the last kRememberedWrites
  // distinct records; forgetting older ones only makes the check stricter). So a
  // different card, a
  // restored backup or another copy of the game that saved to the same
  // folder is detected before this game writes, and this game's verified
  // save isn't outranked behind its back. A check, not a lock: a write that
  // lands between the check and this game's write isn't seen (ADR-0004,
  // closeout N4). A slot that can't be read is
  // written only if the player agreed to replace it (open() with a
  // Consent); otherwise nothing is written (Failure::Storage).
  bool save(const PortableState& state);

  // The player's confirmed "Restart this role": consent to discard this
  // role's progress on this card, whatever the slots hold (review round 5,
  // P3). So it reads both slots afresh rather than checking them against
  // what this game knows, and works in any state: slots that are closed,
  // changed, or that refused a read before a save.
  //
  // The newest record that can be read, if any, is written last (U1), so a
  // restart that fails leaves it untouched: the other slot first gets the
  // fresh state, numbered above it, and only once that reads back as
  // written is the newest overwritten too. From then on the fresh state
  // outranks everything left, as in an ordinary save, so the restart is
  // done even if that last write fails. With no readable record, the slot
  // that couldn't be read goes first, and the restart is done only when
  // each slot holds the fresh state, or (if its write returned true, P4) no
  // record at all, and at least one holds the fresh state (U8).
  //
  // A slot counts as holding the fresh state if it reads back as the very
  // record written, even if the write reported failure (P5): the player has
  // already agreed to lose what it held. On failure it stops at the first
  // slot it couldn't clear, which unreadablePath() then names; the slots'
  // bookkeeping is left as it was, apart from remembering the writes.
  struct Restarted {
    bool done = false;
    // Not done, and the newest record that could be read was there and is
    // untouched (it was never written).
    bool kept = false;
    // Not done, and the slot named by unreadablePath() couldn't be read
    // back, or now holds a record that may load in place of the kept one.
    bool unknown = false;
    // Not done, and with no readable record to keep, the other slot now
    // holds the fresh state.
    bool freshLeft = false;
    // Kept, and the record kept is the one this game last loaded or verified
    // (closeout review, P-A): a read that failed during the restart can
    // make it keep an older record, while the newer one is written over.
    bool keptLatest = false;
  };
  Restarted restart(const PortableState& fresh);

  // True if open() was last called for this adventure and role and could
  // read the slots; false after Found::Unavailable, so a caller opens them
  // again before playing on.
  bool isFor(const std::string& adventureId, const std::string& roleId) const;

  // Forgets the role the slots were opened for and frees what they keep of
  // it (the newest record's bytes, the ids and paths), as before any open().
  // Called when the player leaves the role, so nothing made for a role
  // outlives it (issue #31). Nothing can be saved until the next open(),
  // which starts from scratch anyway.
  void close();

  // The first slot path the last open() couldn't read or use (see
  // problem()), or "". After a restart() that wasn't done, the slot it
  // couldn't clear.
  const std::string& unreadablePath() const { return unreadablePath_; }

  // Why the last open() couldn't use the slot unreadablePath() names, so a
  // screen can say what would help: retrying, or a newer version of the
  // game. A kept file (LaterFormat, TooLarge) is named before a read that
  // failed. Kept until the next open() or restart(); a restart() clears it,
  // done or not, since it may have replaced the file it named.
  enum class Problem : std::uint8_t {
    None,
    ReadFailed,   // the read failed: the card may be fine once remounted
    LaterFormat,  // a record of a later save format (isLaterSaveFormat)
    TooLarge,     // over kMaxSaveRecordBytes: possibly a later version's record
  };
  Problem problem() const { return problem_; }

  // Why the last save() failed, so a screen can say so without
  // blaming the card for the content.
  enum class Failure : std::uint8_t {
    None,
    TooLarge,   // the record would be over kMaxSaveRecordBytes: the content's doing
    Exhausted,  // the newest record has the largest sequence (only a crafted one)
    Storage,    // the write, or reading it back, failed
    Closed,     // after Found::Unavailable the slots refuse to save
    Changed,    // the slots no longer hold what this game loaded or saved
  };
  Failure lastFailure() const { return lastFailure_; }

 private:
  // Whether the slots still hold what this game knows; see save().
  bool unchanged();
  // Writes `record` to `path`, remembering it as this game's own (see
  // written_). Returns what Storage::write returned.
  bool writeOwn(const std::string& path, const std::string& record);
  bool isOwnWrite(const std::string& bytes) const;

  Storage& storage_;
  std::string adventureId_;
  std::string roleId_;
  std::string unreadablePath_;
  int newestSlot_ = -1;  // -1: no valid record known
  std::uint64_t newestSequence_ = 0;
  // The newest record's bytes, as loaded or last verified: what the newest
  // slot must still hold before the next write.
  std::string newestRecord_;
  // CRC-32s of the records written to storage since the slots were opened or
  // a save verified: any of them may have landed without verifying. Only
  // writes actually issued count (review round 5, P2); a ring of the last
  // kRememberedWrites distinct records, no heap.
  static constexpr int kRememberedWrites = 8;
  std::uint32_t written_[kRememberedWrites] = {};
  int writtenCount_ = 0;  // since cleared; the ring holds the last ones
  // The last open() could read the slots, so saving is allowed. False before
  // any open() and after Found::Unavailable.
  bool usable_ = false;
  // After Found::Unavailable beside a valid record: the consent the player
  // would give (hasReadableRecord()); otherwise its slot is -1.
  Consent consent_;
  // The slot the player agreed to replace (open() with a Consent), until a
  // save replaces it; else -1. Its contents don't matter, whatever it reads
  // as by then.
  int replaceable_ = -1;
  Failure lastFailure_ = Failure::None;
  Problem problem_ = Problem::None;
};

}  // namespace tandem::detail

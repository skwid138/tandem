#include "save.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <vector>

#include "text.hpp"

namespace tandem::detail {

namespace {

constexpr std::string_view kHeader = "tandem-save 1\n";
// What every version's first line starts with (isLaterSaveFormat).
constexpr std::string_view kMagic = "tandem-save ";
constexpr std::size_t kCrcLineLength = 12;  // "crc " + 8 hex digits
constexpr std::uint64_t kMaxSequence = std::numeric_limits<std::uint64_t>::max();

void appendList(std::string& out, std::string_view key, const std::vector<std::string>& names) {
  out.append(key);
  for (const std::string& n : names) {
    out.push_back(' ');
    out += n;
  }
  out.push_back('\n');
}

void appendHex32(std::string& out, std::uint32_t v) {
  static constexpr char kDigits[] = "0123456789abcdef";
  for (int shift = 28; shift >= 0; shift -= 4) {
    out.push_back(kDigits[(v >> shift) & 0xFu]);
  }
}

bool parseHex32(std::string_view s, std::uint32_t& out) {
  if (s.size() != 8) {
    return false;
  }
  std::uint32_t v = 0;
  for (char c : s) {
    std::uint32_t d = 0;
    if (c >= '0' && c <= '9') {
      d = static_cast<std::uint32_t>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      d = static_cast<std::uint32_t>(c - 'a' + 10);
    } else {
      return false;
    }
    v = (v << 4) | d;
  }
  out = v;
  return true;
}

// The canonical decimal the encoder writes: 1 to 2^64 - 1, no leading zero.
// Every value the encoder can write parses (review round 1, T5).
bool parseSequence(std::string_view s, std::uint64_t& out) {
  if (s.empty() || s[0] == '0') {
    return false;
  }
  std::uint64_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') {
      return false;
    }
    const auto digit = static_cast<std::uint64_t>(c - '0');
    if (v > (kMaxSequence - digit) / 10) {
      return false;  // would overflow
    }
    v = v * 10 + digit;
  }
  out = v;
  return true;
}

// The record lists flags and items sorted and once each; that is what the
// decoder accepts.
PortableState canonicalState(const PortableState& state) {
  PortableState canonical = state;
  for (std::vector<std::string>* list : {&canonical.flags, &canonical.items}) {
    std::sort(list->begin(), list->end());
    list->erase(std::unique(list->begin(), list->end()), list->end());
  }
  return canonical;
}

// Splits "a b c" into identifiers; "" is the empty list.
bool parseNames(std::string_view s, std::vector<std::string>& out) {
  out.clear();
  if (s.empty()) {
    return true;
  }
  std::size_t start = 0;
  while (true) {
    const std::size_t space = s.find(' ', start);
    const std::string_view name = s.substr(start, space == std::string_view::npos ? s.npos : space - start);
    if (!isIdentifier(name)) {
      return false;
    }
    // Sorted and without duplicates, as the encoder writes them: anything
    // else wasn't written by this engine.
    if (!out.empty() && !(out.back() < name)) {
      return false;
    }
    out.emplace_back(name);
    if (space == std::string_view::npos) {
      return true;
    }
    start = space + 1;
  }
}

// Reads "key" or "key value" lines in a fixed order.
class Lines {
 public:
  explicit Lines(std::string_view body) : rest_(body) {}

  bool field(std::string_view key, std::string_view& value) {
    const std::size_t end = rest_.find('\n');
    if (end == std::string_view::npos) {
      return false;
    }
    const std::string_view line = rest_.substr(0, end);
    rest_.remove_prefix(end + 1);
    if (line == key) {
      value = std::string_view();
      return true;
    }
    if (line.size() > key.size() && line.substr(0, key.size()) == key && line[key.size()] == ' ') {
      value = line.substr(key.size() + 1);
      return true;
    }
    return false;
  }

  bool atEnd() const { return rest_.empty(); }

 private:
  std::string_view rest_;
};

}  // namespace

std::uint32_t crc32(std::string_view data) {
  // Bitwise rather than table-driven: records are a few hundred bytes and
  // saves are rare, so 1 KB of table in flash buys nothing.
  std::uint32_t crc = 0xFFFFFFFFu;
  for (char ch : data) {
    crc ^= static_cast<unsigned char>(ch);
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

std::string encodeSaveRecord(std::uint64_t sequence, std::string_view adventureId, std::string_view roleId,
                             const PortableState& state) {
  std::string out(kHeader);
  out += "seq " + std::to_string(sequence) + "\n";
  out.append("adventure ").append(adventureId).push_back('\n');
  out.append("role ").append(roleId).push_back('\n');
  out += "scene " + state.scene + "\n";
  appendList(out, "flags", state.flags);
  appendList(out, "items", state.items);
  const std::uint32_t crc = crc32(out);
  out += "crc ";
  appendHex32(out, crc);
  out.push_back('\n');
  return out;
}

bool decodeSaveRecord(std::string_view data, std::string_view adventureId, std::string_view roleId,
                      SaveRecord& out) {
  // The format first: a newer engine's record is not this engine's to read.
  if (data.substr(0, kHeader.size()) != kHeader) {
    return false;
  }
  // Complete and intact: the last line is the CRC of everything before it.
  // A torn write loses at least the final '\n'.
  if (data.back() != '\n') {
    return false;
  }
  const std::size_t prevNewline = data.rfind('\n', data.size() - 2);
  if (prevNewline == std::string_view::npos || prevNewline + 1 < kHeader.size()) {
    return false;
  }
  const std::size_t crcStart = prevNewline + 1;
  const std::string_view crcLine = data.substr(crcStart, data.size() - 1 - crcStart);
  std::uint32_t stored = 0;
  if (crcLine.size() != kCrcLineLength || crcLine.substr(0, 4) != "crc " || !parseHex32(crcLine.substr(4), stored)) {
    return false;
  }
  if (crc32(data.substr(0, crcStart)) != stored) {
    return false;
  }

  SaveRecord record;
  Lines lines(data.substr(kHeader.size(), crcStart - kHeader.size()));
  std::string_view v;
  if (!lines.field("seq", v) || !parseSequence(v, record.sequence)) {
    return false;
  }
  // Another adventure's or role's record (a copied file, a renamed role) is
  // not this role's progress.
  if (!lines.field("adventure", v) || v != adventureId) {
    return false;
  }
  if (!lines.field("role", v) || v != roleId) {
    return false;
  }
  if (!lines.field("scene", v) || !isIdentifier(v)) {
    return false;
  }
  record.state.scene = std::string(v);
  if (!lines.field("flags", v) || !parseNames(v, record.state.flags)) {
    return false;
  }
  if (!lines.field("items", v) || !parseNames(v, record.state.items) || !lines.atEnd()) {
    return false;
  }
  out = std::move(record);
  return true;
}

bool isLaterSaveFormat(std::string_view data) {
  if (data.substr(0, kMagic.size()) != kMagic) {
    return false;
  }
  const std::size_t end = data.find('\n', kMagic.size());
  if (end == std::string_view::npos) {
    return false;  // torn within its first line: no version's record
  }
  // Digits only, no leading zero, and not this format. No number is parsed,
  // so no version, however long, can overflow anything.
  const std::string_view version = data.substr(kMagic.size(), end - kMagic.size());
  if (version.empty() || version[0] == '0' || version == "1") {
    return false;
  }
  for (char c : version) {
    if (c < '0' || c > '9') {
      return false;
    }
  }
  return true;
}

std::string slotPath(std::string_view adventureId, std::string_view roleId, int slot) {
  std::string p(adventureId);
  p += "/slot";
  p += std::to_string(slot);
  p.push_back('/');
  p.append(roleId);
  p += ".sav";
  return p;
}

void SaveSlots::close() {
  // Swapped with empty strings, not assigned: libstdc++ keeps a string's
  // buffer when a short string is assigned or moved into it.
  std::string().swap(adventureId_);
  std::string().swap(roleId_);
  std::string().swap(unreadablePath_);
  std::string().swap(newestRecord_);
  std::string().swap(consent_.readable);
  consent_.slot = -1;
  newestSlot_ = -1;
  newestSequence_ = 0;
  writtenCount_ = 0;
  usable_ = false;
  replaceable_ = -1;
  lastFailure_ = Failure::None;
  problem_ = Problem::None;
}

SaveSlots::Found SaveSlots::open(const std::string& adventureId, const std::string& roleId, PortableState& out,
                                 const Consent* agreed) {
  adventureId_ = adventureId;
  roleId_ = roleId;
  newestSlot_ = -1;
  newestSequence_ = 0;
  usable_ = false;
  consent_ = Consent{};
  replaceable_ = -1;
  unreadablePath_.clear();
  problem_ = Problem::None;
  newestRecord_.clear();
  writtenCount_ = 0;
  bool anyFile = false;
  int failed = -1;  // the first slot that couldn't be read
  int failures = 0;
  int kept = 0;  // slots holding a file a later version may have written
  SaveRecord newest;
  std::string newestBytes;
  for (int slot = 0; slot < 2; ++slot) {
    const std::string path = slotPath(adventureId, roleId, slot);
    const ReadResult data = storage_.read(path, kMaxSaveRecordBytes);
    if (data.status == ReadResult::Status::Missing) {
      continue;
    }
    // Too large or unreadable still means a save file existed.
    anyFile = true;
    // A read that failed says nothing about the bytes: the slot may hold
    // good progress (a card pulled or not yet remounted).
    Problem here = Problem::None;
    if (data.status == ReadResult::Status::Failed) {
      ++failures;
      here = Problem::ReadFailed;
      if (failed < 0) {
        failed = slot;
      }
    } else if (data.status == ReadResult::Status::TooLarge) {
      // This engine never writes a record this large, and doesn't read one
      // (it would only cost RAM), so it can't tell a later version's record
      // from anything else: kept (amendment of 2026-12-13).
      ++kept;
      here = Problem::TooLarge;
    } else if (data.ok() && isLaterSaveFormat(data.data)) {
      ++kept;
      here = Problem::LaterFormat;
    }
    // A kept file is named before a read that failed: it is what a restart
    // would destroy, and what a newer version of the game would read
    // (review B1-1).
    if (here != Problem::None &&
        (unreadablePath_.empty() || (problem_ == Problem::ReadFailed && here != Problem::ReadFailed))) {
      unreadablePath_ = path;
      problem_ = here;
    }
    SaveRecord record;
    if (!data.ok() || !decodeSaveRecord(data.data, adventureId, roleId, record)) {
      continue;
    }
    // Equal sequences can't come from this engine; keep slot 0 then.
    if (newestSlot_ < 0 || record.sequence > newestSequence_) {
      newestSlot_ = slot;
      newestSequence_ = record.sequence;
      newest = std::move(record);
      newestBytes = data.data;
    }
  }
  // A file a later version may have written holds the role, even beside a
  // valid record: a newer game saves to the slot that doesn't hold its
  // newest record, so the other slot may well hold this engine's older one.
  // Playing on from that would go back silently, and the next save would
  // replace the newer progress. No consent is offered: only a confirmed
  // restart replaces it (amendment of 2026-12-13).
  if (kept > 0) {
    newestSlot_ = -1;
    newestSequence_ = 0;
    return Found::Unavailable;
  }
  // A slot that couldn't be read may hold the newest progress: saves
  // alternate, so it may be the newer of the two. Starting fresh would save
  // over both slots within two moves; playing on from the other slot would
  // go back silently, and its next save would overwrite that slot (review
  // round 4, R1). So wait until it can be read, unless the player agreed to
  // replace it, and the slots are still as that agreement named them: the
  // same slot fails, and the other holds the same bytes. Otherwise the
  // agreement would cover something the player never saw, such as the
  // newer slot on a flaky card, or another card (review round 5, P1).
  const bool readableBeside = failures == 1 && newestSlot_ >= 0;
  const bool asAgreed = agreed != nullptr && readableBeside && failed == agreed->slot && newestBytes == agreed->readable;
  if (failures > 0 && !asAgreed) {
    if (readableBeside) {
      consent_.slot = failed;
      consent_.readable = std::move(newestBytes);
    }
    newestSlot_ = -1;
    newestSequence_ = 0;
    return Found::Unavailable;
  }
  usable_ = true;
  replaceable_ = failed;  // as agreed: the slot the player agreed to replace
  if (newestSlot_ >= 0) {
    newestRecord_ = std::move(newestBytes);
    out = std::move(newest.state);
    return Found::Record;
  }
  return anyFile ? Found::Unreadable : Found::Nothing;
}

bool SaveSlots::save(const PortableState& state) {
  // Slots that couldn't be read may hold newer progress than anything known
  // here (Found::Unavailable): never write over them.
  if (!usable_) {
    lastFailure_ = Failure::Closed;
    return false;
  }
  // A crafted record may carry the largest sequence; there is no next one,
  // and writing anything the decoder would reject only loses progress.
  if (newestSlot_ >= 0 && newestSequence_ == kMaxSequence) {
    lastFailure_ = Failure::Exhausted;
    return false;
  }
  const int target = newestSlot_ < 0 ? 0 : 1 - newestSlot_;
  const std::uint64_t sequence = newestSlot_ < 0 ? 1 : newestSequence_ + 1;
  const PortableState canonical = canonicalState(state);
  const std::string path = slotPath(adventureId_, roleId_, target);
  std::string record = encodeSaveRecord(sequence, adventureId_, roleId_, canonical);
  // Never write what open() would refuse to read.
  if (record.size() > kMaxSaveRecordBytes) {
    lastFailure_ = Failure::TooLarge;
    return false;
  }
  if (!unchanged()) {
    return false;  // lastFailure_ says why
  }
  lastFailure_ = Failure::Storage;  // until the record has read back as itself
  // Until it verifies, the target slot may hold this record: a write that
  // failed can still have landed. unchanged() accepts it there.
  if (!writeOwn(path, record)) {
    return false;
  }
  // The save counts only once it reads back as this very record (ADR-0004):
  // a write that claims success but didn't stick, or a read served from a
  // stale cache, must not become the newest known-good record, or the next
  // save would overwrite the real one. Decoding checks what open() will
  // check; the comparison checks it is the save just made.
  const ReadResult back = storage_.read(path, kMaxSaveRecordBytes);
  if (!back.ok()) {
    return false;
  }
  SaveRecord check;
  if (!decodeSaveRecord(back.data, adventureId_, roleId_, check) || check.sequence != sequence ||
      check.state.scene != canonical.scene || check.state.flags != canonical.flags ||
      check.state.items != canonical.items) {
    return false;
  }
  newestSlot_ = target;
  newestSequence_ = sequence;
  newestRecord_ = std::move(record);
  writtenCount_ = 0;
  replaceable_ = -1;  // replaced
  lastFailure_ = Failure::None;
  return true;
}

// Before any write (review round 4, R2): the slots must still hold what this
// game last loaded or saved. Otherwise a different card with the same
// adventure and role, a restored backup, or another copy of the game saving
// to the same folder could lose its progress to this game's, or this game's
// new save could sit below a higher sequence it never saw. The newest record
// must be exactly the one known: that is what tells this card from another.
// Two reads per save, and saves come one per state change.
bool SaveSlots::unchanged() {
  const int target = newestSlot_ < 0 ? 0 : 1 - newestSlot_;  // as save() picks it
  for (int slot = 0; slot < 2; ++slot) {
    // The slot the player agreed to replace, whatever it holds or reads as
    // by now: a flaky slot that reads again must not undo the agreement
    // (review round 5, U4). The newest record, checked in its own turn,
    // still tells this card from another.
    if (slot == replaceable_) {
      continue;
    }
    const ReadResult data = storage_.read(slotPath(adventureId_, roleId_, slot), kMaxSaveRecordBytes);
    if (data.status == ReadResult::Status::Failed) {
      // Only the slot the player agreed to replace may be written unread
      // (checked below). Any other may have been written since it was last
      // read, by another copy of the game, so it may hold newer progress;
      // that the game read it once is no proof (found by the model test,
      // test_save_model.cpp). A slot that stays unreadable couldn't verify a
      // save anyway.
      lastFailure_ = Failure::Storage;
      return false;
    }
    if (slot == newestSlot_) {
      if (!data.ok() || data.data != newestRecord_) {
        lastFailure_ = Failure::Changed;
        return false;
      }
      continue;
    }
    // A file a later version may have written since the slots were opened
    // (a newer game on the same card, or the card swapped): kept, as open()
    // keeps it (amendment of 2026-12-13).
    if (data.status == ReadResult::Status::TooLarge || (data.ok() && isLaterSaveFormat(data.data))) {
      lastFailure_ = Failure::Changed;
      return false;
    }
    SaveRecord record;
    if (!data.ok() || !decodeSaveRecord(data.data, adventureId_, roleId_, record)) {
      continue;  // holds no progress of this role
    }
    // Behind the newest record, as open() ranks them: an older sequence, or
    // the same one in slot 1 when the newest is in slot 0 (open() keeps
    // slot 0 on a tie). With none known, nothing is behind. Equal
    // sequences come only from restarts that failed part-way, or a crafted
    // card (found by the model test's liveness check).
    if (record.sequence < newestSequence_ || (record.sequence == newestSequence_ && newestSlot_ == 0)) {
      continue;
    }
    // This game's own write that didn't verify, in the slot this save
    // replaces. Anywhere else it would stay, and might outrank this save:
    // with no record known, a restart that failed part-way can leave its
    // fresh state numbered 2 in slot 1 (found by the model test).
    if (slot == target && isOwnWrite(data.data)) {
      continue;
    }
    lastFailure_ = Failure::Changed;
    return false;
  }
  return true;
}

bool SaveSlots::writeOwn(const std::string& path, const std::string& record) {
  // Each distinct record once: retries of the same save would otherwise
  // fill the ring and push out an earlier write that landed (review round
  // 5 re-check, Q1).
  if (!isOwnWrite(record)) {
    written_[writtenCount_ % kRememberedWrites] = crc32(record);
    ++writtenCount_;
  }
  return storage_.write(path, record);
}

bool SaveSlots::isOwnWrite(const std::string& bytes) const {
  const std::uint32_t crc = crc32(bytes);
  const int remembered = std::min(writtenCount_, kRememberedWrites);
  for (int i = 0; i < remembered; ++i) {
    if (written_[i] == crc) {
      return true;
    }
  }
  return false;
}

SaveSlots::Restarted SaveSlots::restart(const PortableState& fresh) {
  Restarted result;
  // Whatever happens next, the last open()'s problem no longer describes the
  // slots: a restart that fails part-way may have replaced the file it named
  // (reviews B1-4, B2-3). A confirmation asked after it warns only of what a
  // fresh open finds (Game checks it again before restarting from an error).
  problem_ = Problem::None;
  // What the slots hold now; the player agreed to lose all of it.
  ReadResult held[2];
  SaveRecord there[2];
  bool valid[2] = {false, false};
  int keep = -1;  // the newest record that can be read: written last (U1)
  for (int slot = 0; slot < 2; ++slot) {
    held[slot] = storage_.read(slotPath(adventureId_, roleId_, slot), kMaxSaveRecordBytes);
    valid[slot] = held[slot].ok() && decodeSaveRecord(held[slot].data, adventureId_, roleId_, there[slot]);
    if (valid[slot] && (keep < 0 || there[slot].sequence > there[keep].sequence)) {
      keep = slot;
    }
  }
  // A crafted record at the largest sequences leaves no room to number the
  // fresh state above it: replace it like any other old progress.
  if (keep >= 0 && there[keep].sequence > kMaxSequence - 2) {
    keep = -1;
  }
  const std::uint64_t base = keep >= 0 ? there[keep].sequence : 0;
  result.keptLatest = keep >= 0 && held[keep].data == newestRecord_;
  int order[2] = {0, 1};
  if (keep >= 0) {
    order[0] = 1 - keep;
    order[1] = keep;
  } else if (held[1].status == ReadResult::Status::Failed && held[0].status != ReadResult::Status::Failed) {
    order[0] = 1;  // the slot that can't be read first: it may hold the newest progress
    order[1] = 0;
  }
  const PortableState canonical = canonicalState(fresh);
  std::string records[2];
  for (int i = 0; i < 2; ++i) {
    records[i] = encodeSaveRecord(base + 1 + static_cast<std::uint64_t>(i), adventureId_, roleId_, canonical);
    if (records[i].size() > kMaxSaveRecordBytes) {
      lastFailure_ = Failure::TooLarge;
      result.kept = keep >= 0;
      return result;
    }
  }
  int newest = -1;  // the position in `order` of the newest verified fresh record
  for (int i = 0; i < 2; ++i) {
    const int slot = order[i];
    const std::string path = slotPath(adventureId_, roleId_, slot);
    const bool wrote = writeOwn(path, records[i]);
    const ReadResult back = storage_.read(path, kMaxSaveRecordBytes);
    if (back.ok() && back.data == records[i]) {
      newest = i;  // the fresh state, as written
      continue;
    }
    if (slot == keep) {
      break;  // the other slot holds the fresh state above it: done, as after an ordinary save
    }
    SaveRecord now;
    const bool record = back.ok() && decodeSaveRecord(back.data, adventureId_, roleId_, now);
    // No record counts as cleared only if the write said it landed: a read
    // can be wrong, and the old record may still be there (P4). Beside a
    // record to keep, only the fresh state itself will do before it is
    // touched.
    // A later format's record isn't a record to decodeSaveRecord, but it is
    // still there: not cleared (review B1-3).
    if (keep < 0 && wrote && back.ok() && !record && !isLaterSaveFormat(back.data)) {
      continue;
    }
    unreadablePath_ = path;
    lastFailure_ = Failure::Storage;
    result.kept = keep >= 0;
    result.unknown = !back.ok() || (record && now.sequence >= base);
    result.freshLeft = newest >= 0;
    return result;
  }
  if (newest < 0) {
    // Both cleared, but neither holds the fresh state (U8).
    unreadablePath_ = slotPath(adventureId_, roleId_, order[0]);
    lastFailure_ = Failure::Storage;
    return result;
  }
  usable_ = true;
  newestSlot_ = order[newest];
  newestSequence_ = base + 1 + static_cast<std::uint64_t>(newest);
  newestRecord_ = std::move(records[newest]);
  replaceable_ = -1;
  consent_ = Consent{};
  unreadablePath_.clear();
  lastFailure_ = Failure::None;
  result.done = true;
  return result;
}

bool SaveSlots::isFor(const std::string& adventureId, const std::string& roleId) const {
  return usable_ && adventureId_ == adventureId && roleId_ == roleId;
}

}  // namespace tandem::detail

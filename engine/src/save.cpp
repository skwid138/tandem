#include "save.hpp"

#include <cstddef>
#include <optional>
#include <vector>

#include "text.hpp"

namespace tandem::detail {

namespace {

constexpr std::string_view kHeader = "tandem-save 1\n";
constexpr std::size_t kCrcLineLength = 12;  // "crc " + 8 hex digits
// 19 decimal digits always fit in 64 bits.
constexpr std::size_t kMaxSequenceDigits = 19;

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

bool parseSequence(std::string_view s, std::uint64_t& out) {
  if (s.empty() || s.size() > kMaxSequenceDigits) {
    return false;
  }
  std::uint64_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') {
      return false;
    }
    v = v * 10 + static_cast<std::uint64_t>(c - '0');
  }
  out = v;
  return true;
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

std::string slotPath(std::string_view adventureId, std::string_view roleId, int slot) {
  std::string p(adventureId);
  p += "/slot";
  p += std::to_string(slot);
  p.push_back('/');
  p.append(roleId);
  p += ".sav";
  return p;
}

SaveSlots::Found SaveSlots::open(const std::string& adventureId, const std::string& roleId, PortableState& out) {
  adventureId_ = adventureId;
  roleId_ = roleId;
  newestSlot_ = -1;
  newestSequence_ = 0;
  bool anyFile = false;
  SaveRecord newest;
  for (int slot = 0; slot < 2; ++slot) {
    const ReadResult data = storage_.read(slotPath(adventureId, roleId, slot), kMaxSaveRecordBytes);
    if (data.status == ReadResult::Status::Missing) {
      continue;
    }
    // Too large or unreadable still means a save file existed.
    anyFile = true;
    SaveRecord record;
    if (!data.ok() || !decodeSaveRecord(data.data, adventureId, roleId, record)) {
      continue;
    }
    // Equal sequences can't come from this engine; keep slot 0 then.
    if (newestSlot_ < 0 || record.sequence > newestSequence_) {
      newestSlot_ = slot;
      newestSequence_ = record.sequence;
      newest = std::move(record);
    }
  }
  if (newestSlot_ >= 0) {
    out = std::move(newest.state);
    return Found::Record;
  }
  return anyFile ? Found::Unreadable : Found::Nothing;
}

bool SaveSlots::save(const PortableState& state) {
  const int target = newestSlot_ < 0 ? 0 : 1 - newestSlot_;
  const std::uint64_t sequence = newestSlot_ < 0 ? 1 : newestSequence_ + 1;
  const std::string path = slotPath(adventureId_, roleId_, target);
  const std::string record = encodeSaveRecord(sequence, adventureId_, roleId_, state);
  // Never write what open() would refuse to read.
  if (record.size() > kMaxSaveRecordBytes) {
    return false;
  }
  if (!storage_.write(path, record)) {
    return false;
  }
  // A write that reports success but didn't stick must not become the
  // newest known-good record: the next save would then overwrite the real
  // one.
  const ReadResult back = storage_.read(path, kMaxSaveRecordBytes);
  if (!back.ok() || back.data != record) {
    return false;
  }
  newestSlot_ = target;
  newestSequence_ = sequence;
  return true;
}

bool SaveSlots::reset(const PortableState& fresh) { return save(fresh) && save(fresh); }

}  // namespace tandem::detail

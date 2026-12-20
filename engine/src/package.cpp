// The compiled role package's reader. See package.hpp; the layout is in
// platform/host/package_writer.hpp and docs/content-format.md.

#include "package.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

#include "save.hpp"  // crc32, encodeSaveRecord
#include "text.hpp"  // isIdentifier

namespace tandem::detail::pkg {

const char* describe(Problem p) {
  switch (p) {
    case Problem::None:
      return "no problem";
    case Problem::Missing:
      return "the package is missing";
    case Problem::Unreadable:
      return "the package can't be read";
    case Problem::Truncated:
      return "the package is cut short";
    case Problem::BadMagic:
      return "not a Tandem package";
    case Problem::NewerFormat:
      return "the package needs a newer engine";
    case Problem::OlderFormat:
      return "the package was made for an older engine: compile it again";
    case Problem::BadHeader:
      return "the package header is damaged";
    case Problem::TooLarge:
      return "the package is larger than this engine allows";
    case Problem::BadGlobal:
      return "the package index is damaged";
    case Problem::BadChunk:
      return "a scene in the package is damaged";
    case Problem::Changed:
      return "the package's parts don't match: it changed on the card, or was copied only in part";
    case Problem::WrongRole:
      return "the package is for another adventure or role: compile it again";
  }
  return "unknown problem";
}

namespace {

constexpr char kMagic[8] = {'T', 'N', 'D', 'M', 'P', 'K', 'G', '\0'};
constexpr char kChunkMagic[4] = {'S', 'C', 'N', '2'};
constexpr std::size_t kGlobalHead = 36;
constexpr std::size_t kSceneEntry = 20;
constexpr std::size_t kItemEntry = 24;
constexpr std::size_t kFlagEntry = 8;
constexpr std::size_t kChunkHead = 68;
constexpr std::size_t kDetailRecord = 12;
constexpr std::size_t kActionRecord = 64;
constexpr std::uint32_t kMaxIndexed = 65535;
// Scenes, items and flags a package may name: each is named by at least one
// TOML value, and the compiler accepts at most kMaxCompiledRoleValues.
constexpr std::uint32_t kMaxNames = static_cast<std::uint32_t>(kMaxCompiledRoleValues);

std::uint16_t rd16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
std::uint32_t rd32(const std::uint8_t* p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}
std::uint32_t crcOf(const std::uint8_t* p, std::size_t n) {
  return crc32(std::string_view(reinterpret_cast<const char*>(p), n));
}

// offset + length within size, without overflow.
bool within(std::uint64_t offset, std::uint64_t length, std::uint64_t size) {
  return offset <= size && length <= size - offset;
}

// The engine draws printable ASCII and breaks paragraphs at '\n'; nothing
// else may reach it (the TOML loader's normalize guarantees the same).
bool displayable(const std::uint8_t* p, std::size_t n) {
  for (std::size_t i = 0; i < n; ++i) {
    if ((p[i] < 0x20 || p[i] > 0x7E) && p[i] != '\n') {
      return false;
    }
  }
  return true;
}

bool oneLine(std::string_view s, std::size_t maxChars) {
  return s.size() <= maxChars && s.find('\n') == std::string_view::npos;
}

// The shape the engine's normalize produces (text.cpp): not empty, no space
// or line break at either end, never two in a row; line breaks only in
// paragraph text. Layout and matching rely on it.
bool normalized(std::string_view s, bool paragraphs) {
  if (s.empty() || s.front() == ' ' || s.back() == ' ' || s.front() == '\n' || s.back() == '\n') {
    return false;
  }
  for (std::size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '\n' && !paragraphs) {
      return false;
    }
    if (i > 0 && (c == ' ' || c == '\n') && (s[i - 1] == ' ' || s[i - 1] == '\n')) {
      return false;
    }
  }
  return true;
}

// normalizeAnswer() form: printable, no spaces, no lower case.
bool answerForm(std::string_view s) {
  for (char c : s) {
    if (c <= ' ' || c > '~' || (c >= 'a' && c <= 'z')) {
      return false;
    }
  }
  return !s.empty();
}

// No two equal names: saves and resume find scenes, items and flags by name.
// Sorts positions rather than views: 2 bytes a name of transient memory,
// at most 6 KB at kMaxNames, beside the package being checked.
template <typename Name>
bool unique(std::uint32_t count, Name name, std::vector<std::uint16_t>& order) {
  order.clear();
  for (std::uint32_t i = 0; i < count; ++i) {
    order.push_back(static_cast<std::uint16_t>(i));
  }
  std::sort(order.begin(), order.end(), [&](std::uint16_t a, std::uint16_t b) { return name(a) < name(b); });
  for (std::size_t i = 1; i < order.size(); ++i) {
    if (name(order[i - 1]) == name(order[i])) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool parseHeader(const std::uint8_t* p, std::size_t n, const Limits& limits, Header& out, Problem& why) {
  if (n < kHeaderBytes) {
    why = Problem::Truncated;
    return false;
  }
  if (std::memcmp(p, kMagic, sizeof kMagic) != 0) {
    why = Problem::BadMagic;
    return false;
  }
  Header h;
  h.containerVersion = rd16(p + 8);
  h.minReader = rd16(p + 10);
  h.authoringFormat = rd16(p + 12);
  // The magic and the two version fields stay in place in every version:
  // they are read before anything a newer layout may have moved (the CRC
  // included), and an engine never guesses.
  if (h.containerVersion == 0) {
    why = Problem::BadHeader;
    return false;
  }
  if (h.minReader > kReaderVersion) {
    why = Problem::NewerFormat;
    return false;
  }
  // A newer container whose oldest reader is this one keeps this layout
  // (that is what the field promises); an older one is compiled again.
  if (h.containerVersion < kContainerVersion) {
    why = Problem::OlderFormat;
    return false;
  }
  if (crcOf(p, 60) != rd32(p + 60) || rd16(p + 14) != kHeaderBytes) {
    why = Problem::BadHeader;
    return false;
  }
  if (h.authoringFormat != kSupportedFormat) {
    why = h.authoringFormat > kSupportedFormat ? Problem::NewerFormat : Problem::BadHeader;
    return false;
  }
  h.fileBytes = rd32(p + 16);
  h.globalOffset = rd32(p + 20);
  h.globalBytes = rd32(p + 24);
  h.globalCrc = rd32(p + 28);
  h.sceneCount = rd32(p + 32);
  h.maxChunk = rd32(p + 36);
  std::memcpy(h.digest, p + 40, sizeof h.digest);
  if (h.fileBytes > limits.maxFileBytes || h.sceneCount > limits.maxScenes) {
    why = Problem::TooLarge;
    return false;
  }
  bool reservedZero = rd32(p + 48) == 0;
  for (std::size_t i = 52; i < 60; ++i) {
    reservedZero = reservedZero && p[i] == 0;
  }
  if (h.globalOffset < kHeaderBytes || !within(h.globalOffset, h.globalBytes, h.fileBytes) || h.sceneCount == 0 ||
      h.sceneCount > kMaxIndexed || h.maxChunk < kChunkHead || h.maxChunk > h.fileBytes || !reservedZero) {
    why = Problem::BadHeader;
    return false;
  }
  out = h;
  return true;
}

// ---- Global -------------------------------------------------------------

std::string_view Global::ref(std::size_t at) const {
  const std::uint32_t off = rd32(bytes_ + at);
  const std::uint32_t len = rd32(bytes_ + at + 4);
  return std::string_view(reinterpret_cast<const char*>(bytes_ + pool_ + off), len);
}

bool Global::check(Problem& why) {
  why = Problem::BadGlobal;
  if (size_ < kGlobalHead || crcOf(bytes_, size_) != header_.globalCrc) {
    return false;
  }
  counts_.scenes = rd32(bytes_);
  counts_.items = rd32(bytes_ + 4);
  counts_.flags = rd32(bytes_ + 8);
  counts_.start = rd32(bytes_ + 12);
  counts_.stringBytes = rd32(bytes_ + 16);
  if (counts_.scenes != header_.sceneCount || counts_.start >= counts_.scenes || counts_.scenes > kMaxNames ||
      counts_.items > kMaxNames || counts_.flags > kMaxNames) {
    return false;
  }
  // Counts are at most 65535 each, so these sums can't overflow 64 bits.
  const std::uint64_t items = kGlobalHead + static_cast<std::uint64_t>(kSceneEntry) * counts_.scenes;
  const std::uint64_t flags = items + static_cast<std::uint64_t>(kItemEntry) * counts_.items;
  const std::uint64_t pool = flags + static_cast<std::uint64_t>(kFlagEntry) * counts_.flags;
  if (!within(pool, counts_.stringBytes, size_) || pool + counts_.stringBytes != size_) {
    return false;  // exactly the stated contents, nothing after
  }
  index_ = kGlobalHead;
  items_ = static_cast<std::size_t>(items);
  flags_ = static_cast<std::size_t>(flags);
  pool_ = static_cast<std::size_t>(pool);
  if (!displayable(bytes_ + pool_, counts_.stringBytes)) {
    return false;
  }
  auto refOk = [&](std::size_t at) { return within(rd32(bytes_ + at), rd32(bytes_ + at + 4), counts_.stringBytes); };
  // The identity: what adventure.toml says this role is, cross-checked when
  // the role opens. Ids are identifiers (saves name them).
  if (!refOk(20) || !refOk(28) || !isIdentifier(ref(20)) || ref(20).size() > kMaxSaveIdChars ||
      !isIdentifier(ref(28)) || ref(28).size() > kMaxSaveIdChars) {
    return false;
  }
  // Ids share the pool's bytes, so their lengths aren't bounded by the
  // package's size; every id is written out at least once in the role's
  // TOML, so a compiled role's ids add up to less than that file.
  std::uint64_t idBytes = 0;
  auto idOk = [&](std::size_t at) {
    if (!refOk(at) || !isIdentifier(ref(at))) {
      return false;
    }
    idBytes += ref(at).size();
    if (idBytes > kMaxCompiledRoleFileBytes) {
      why = Problem::TooLarge;
      return false;
    }
    return true;
  };
  // The chunks follow the global section in index order, each where the one
  // before ends, and the last ends the file: chunks can't overlap, so the
  // CRCs below read each byte once.
  std::uint64_t next = static_cast<std::uint64_t>(header_.globalOffset) + header_.globalBytes;
  std::uint32_t largest = 0;
  for (std::uint32_t i = 0; i < counts_.scenes; ++i) {
    const std::size_t at = index_ + kSceneEntry * i;
    if (!idOk(at)) {
      return false;
    }
    const ChunkEntry c = chunk(i);
    if (c.offset != next || !within(c.offset, c.bytes, header_.fileBytes) || c.bytes > header_.maxChunk ||
        c.bytes < kChunkHead) {
      return false;
    }
    next += c.bytes;
    largest = c.bytes > largest ? c.bytes : largest;
  }
  if (next != header_.fileBytes) {
    return false;
  }
  // The header's largest chunk must be the largest chunk indexed, as the
  // compiler writes it: a reader that sizes a buffer by it (a future
  // bounded-residency source) must never reserve memory no chunk needs.
  if (largest != header_.maxChunk) {
    return false;
  }
  std::uint64_t itemText = 0;
  for (std::uint32_t i = 0; i < counts_.items; ++i) {
    const std::size_t at = items_ + kItemEntry * i;
    itemText += static_cast<std::uint64_t>(rd32(bytes_ + at + 12)) + rd32(bytes_ + at + 20);
    if (itemText > kMaxItemTextBytes) {
      why = Problem::TooLarge;
      return false;
    }
    if (!idOk(at) || !refOk(at + 8) || !refOk(at + 16) || !oneLine(ref(at + 8), kMaxItemNameChars) ||
        !normalized(ref(at + 8), false) || !normalized(ref(at + 16), true)) {
      return false;
    }
  }
  for (std::uint32_t i = 0; i < counts_.flags; ++i) {
    if (!idOk(flags_ + kFlagEntry * i)) {
      return false;
    }
  }
  std::vector<std::uint16_t> order;
  order.reserve(std::max({counts_.scenes, counts_.items, counts_.flags}));
  if (!unique(counts_.scenes, [&](std::uint32_t i) { return sceneId(i); }, order) ||
      !unique(counts_.items, [&](std::uint32_t i) { return itemId(i); }, order) ||
      !unique(counts_.flags, [&](std::uint32_t i) { return flagName(i); }, order)) {
    return false;
  }
  why = Problem::None;
  return true;
}

bool Global::adopt(const Header& header, const std::uint8_t* bytes, std::size_t n, Problem& why) {
  header_ = header;
  bytes_ = bytes;
  size_ = n;
  return check(why);
}

void Global::clear() {
  header_ = Header();
  counts_ = Counts();
  bytes_ = nullptr;
  size_ = 0;
  index_ = items_ = flags_ = pool_ = 0;
}

std::string_view Global::adventureId() const { return ref(20); }
std::string_view Global::roleId() const { return ref(28); }
std::string_view Global::sceneId(std::uint32_t i) const { return ref(index_ + kSceneEntry * i); }
ChunkEntry Global::chunk(std::uint32_t i) const {
  const std::uint8_t* e = bytes_ + index_ + kSceneEntry * i + 8;
  return ChunkEntry{rd32(e), rd32(e + 4), rd32(e + 8)};
}
std::string_view Global::itemId(std::uint32_t i) const { return ref(items_ + kItemEntry * i); }
std::string_view Global::itemName(std::uint32_t i) const { return ref(items_ + kItemEntry * i + 8); }
std::string_view Global::itemDescription(std::uint32_t i) const { return ref(items_ + kItemEntry * i + 16); }
std::string_view Global::flagName(std::uint32_t i) const { return ref(flags_ + kFlagEntry * i); }

// Linear: called on resume, reload and save-record conversion, never per
// frame or key.
int Global::findScene(std::string_view id) const {
  for (std::uint32_t i = 0; i < counts_.scenes; ++i) {
    if (sceneId(i) == id) {
      return static_cast<int>(i);
    }
  }
  return -1;
}
int Global::findItem(std::string_view id) const {
  for (std::uint32_t i = 0; i < counts_.items; ++i) {
    if (itemId(i) == id) {
      return static_cast<int>(i);
    }
  }
  return -1;
}
int Global::findFlag(std::string_view name) const {
  for (std::uint32_t i = 0; i < counts_.flags; ++i) {
    if (flagName(i) == name) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

// ---- SceneView ----------------------------------------------------------

namespace {

struct ChunkLayout {
  std::uint32_t details, actions, conds, effects, answers, records, recordBytes, pool;
  std::size_t detailAt, actionAt, condAt, effectAt, answerAt, poolAt;
};

bool layoutOf(const std::uint8_t* p, std::size_t n, ChunkLayout& l) {
  if (n < kChunkHead) {
    return false;
  }
  l.details = rd32(p + 20);
  l.actions = rd32(p + 24);
  l.conds = rd32(p + 28);
  l.effects = rd32(p + 32);
  l.answers = rd32(p + 36);
  l.records = rd32(p + 40);
  l.recordBytes = rd32(p + 44);
  l.pool = rd32(p + 48);
  if (l.details > kMaxIndexed || l.actions > kMaxIndexed || l.conds > kMaxIndexed || l.effects > kMaxIndexed ||
      l.answers > kMaxIndexed || l.records > kMaxIndexed) {
    return false;
  }
  // Counts are at most 65535 each, so these sums can't overflow 64 bits.
  const std::uint64_t detailAt = kChunkHead;
  const std::uint64_t actionAt = detailAt + kDetailRecord * l.details;
  const std::uint64_t condAt = actionAt + kActionRecord * l.actions;
  const std::uint64_t effectAt = condAt + 4ull * l.conds;
  const std::uint64_t answerAt = effectAt + 2ull * l.effects + (l.effects % 2 ? 2 : 0);
  const std::uint64_t recordAt = answerAt + 8ull * l.answers;
  const std::uint64_t poolAt = recordAt + static_cast<std::uint64_t>(l.recordBytes);
  if (poolAt + l.pool != n) {
    return false;  // exactly the stated contents, nothing after
  }
  l.detailAt = static_cast<std::size_t>(detailAt);
  l.actionAt = static_cast<std::size_t>(actionAt);
  l.condAt = static_cast<std::size_t>(condAt);
  l.effectAt = static_cast<std::size_t>(effectAt);
  l.answerAt = static_cast<std::size_t>(answerAt);
  l.poolAt = static_cast<std::size_t>(poolAt);
  return true;
}

}  // namespace

bool SceneView::check(const std::uint8_t* p, std::size_t n, std::uint32_t sceneIndex, const Global& global,
                      Problem& why) {
  why = Problem::BadChunk;
  const Counts& counts = global.counts();
  ChunkLayout l{};
  if (!layoutOf(p, n, l) || std::memcmp(p, kChunkMagic, 4) != 0 || rd32(p + 4) != sceneIndex || rd32(p + 8) > 1) {
    return false;
  }
  // A chunk of another compile: its flag and item indices mean other
  // names. The engine treats it as content that changed, never as this
  // package's scene.
  if (std::memcmp(p + 12, global.header().digest, 8) != 0) {
    why = Problem::Changed;
    return false;
  }
  // The layout keeps a typed record section per chunk for later record
  // types (an interactive panel, say). This engine knows none, so a chunk
  // that carries one was compiled for a newer engine.
  if (l.records != 0) {
    why = Problem::NewerFormat;
    return false;
  }
  if (l.recordBytes != 0) {
    return false;
  }
  const bool ending = rd32(p + 8) == 1;
  if (ending && l.actions != 0) {
    return false;  // an ending has no actions (spec)
  }
  if (!displayable(p + l.poolAt, l.pool)) {
    return false;
  }
  auto refOk = [&](std::size_t at) { return within(rd32(p + at), rd32(p + at + 4), l.pool); };
  // A span of a shared table (conditions, effects, answers). The compiler
  // writes each list after the one before, so a table's spans add up to its
  // size. Spans that overlap would let one large span be named by every
  // action, and anything that copies a scene (a decoder, a test, a future
  // source) would copy it once per action: each table's counts are summed
  // and must fit in it, which bounds such a copy by the chunk's size.
  std::uint64_t condsUsed = 0;
  std::uint64_t effectsUsed = 0;
  std::uint64_t answersUsed = 0;
  auto spanOk = [&](std::size_t at, std::uint32_t limit, std::uint64_t& used) {
    used += rd16(p + at + 2);
    return static_cast<std::uint32_t>(rd16(p + at)) + rd16(p + at + 2) <= limit && used <= limit;
  };
  auto text = [&](std::size_t at) {
    return std::string_view(reinterpret_cast<const char*>(p + l.poolAt + rd32(p + at)), rd32(p + at + 4));
  };
  if (!refOk(52) || !refOk(60) || !oneLine(text(52), kMaxTitleChars) || !normalized(text(52), false) ||
      !normalized(text(60), true)) {
    return false;
  }
  // The display budget: every ref's length, as the layout would show it.
  {
    std::uint64_t shown = static_cast<std::uint64_t>(rd32(p + 56)) + rd32(p + 64);
    for (std::uint32_t d = 0; d < l.details; ++d) {
      shown += rd32(p + l.detailAt + kDetailRecord * d + 8);
    }
    for (std::uint32_t a = 0; a < l.actions; ++a) {
      for (std::size_t r = 0; r < 4; ++r) {
        shown += rd32(p + l.actionAt + kActionRecord * a + 8 * r + 4);
      }
    }
    for (std::uint32_t k = 0; k < l.answers; ++k) {
      shown += rd32(p + l.answerAt + 8 * k + 4);
    }
    if (shown > kMaxSceneTextBytes) {
      why = Problem::TooLarge;
      return false;
    }
  }
  for (std::uint32_t c = 0; c < l.conds; ++c) {
    const std::uint8_t* r = p + l.condAt + 4 * c;
    const std::uint32_t limit = r[0] == 0 ? counts.flags : counts.items;
    if (r[0] > 1 || r[1] > 1 || rd16(r + 2) >= limit) {
      return false;
    }
  }
  for (std::uint32_t d = 0; d < l.details; ++d) {
    const std::size_t at = l.detailAt + kDetailRecord * d;
    if (!spanOk(at, l.conds, condsUsed) || !refOk(at + 4) || !normalized(text(at + 4), true)) {
      return false;
    }
  }
  for (std::uint32_t a = 0; a < l.actions; ++a) {
    const std::size_t at = l.actionAt + kActionRecord * a;
    for (std::size_t r = 0; r < 4; ++r) {
      if (!refOk(at + 8 * r)) {
        return false;
      }
    }
    if (!oneLine(text(at), kMaxLabelChars) || !normalized(text(at), false)) {
      return false;
    }
    if (!text(at + 8).empty() && !normalized(text(at + 8), true)) {
      return false;  // a result text, when there is one
    }
    if (!spanOk(at + 32, l.conds, condsUsed) || !spanOk(at + 52, l.answers, answersUsed)) {
      return false;
    }
    // clear, set (flags) and take, give (items): every index in range.
    for (std::size_t e = 0; e < 4; ++e) {
      const std::size_t s = at + 36 + 4 * e;
      if (!spanOk(s, l.effects, effectsUsed)) {
        return false;
      }
      const std::uint32_t limit = e < 2 ? counts.flags : counts.items;
      for (std::uint32_t k = 0; k < rd16(p + s + 2); ++k) {
        if (rd16(p + l.effectAt + 2 * (static_cast<std::size_t>(rd16(p + s)) + k)) >= limit) {
          return false;
        }
      }
    }
    const std::uint16_t target = rd16(p + at + 56);
    const std::uint8_t flags = p[at + 58];
    const std::uint8_t maxLength = p[at + 59];
    // No record section to point into (above): every action's record field
    // is "none", and the reserved field is zero.
    if ((target != kNoIndex16 && target >= counts.scenes) || (flags & ~1u) != 0 || maxLength < 1 ||
        maxLength > kMaxMaxLength || rd16(p + at + 60) != kNoIndex16 || rd16(p + at + 62) != 0) {
      return false;
    }
    if (flags & 1u) {
      // A prompt: its text, at least one answer, each typeable at this length.
      if (rd16(p + at + 54) == 0 || !normalized(text(at + 16), true) || text(at + 16).size() > kMaxPromptChars ||
          !normalized(text(at + 24), true)) {
        return false;
      }
      for (std::uint32_t k = 0; k < rd16(p + at + 54); ++k) {
        const std::size_t ra = l.answerAt + 8 * (static_cast<std::size_t>(rd16(p + at + 52)) + k);
        if (!refOk(ra) || !answerForm(text(ra)) || text(ra).size() > maxLength) {
          return false;
        }
      }
    } else if (rd16(p + at + 54) != 0 || !text(at + 16).empty() || !text(at + 24).empty()) {
      return false;  // prompt fields without a prompt
    }
  }
  why = Problem::None;
  return true;
}

SceneView::SceneView(const std::uint8_t* p, std::size_t n) : p_(p) {
  ChunkLayout l{};
  layoutOf(p, n, l);  // checked before any view is made
  details_ = l.details;
  actions_ = l.actions;
  detailAt_ = l.detailAt;
  actionAt_ = l.actionAt;
  condAt_ = l.condAt;
  effectAt_ = l.effectAt;
  answerAt_ = l.answerAt;
  poolAt_ = l.poolAt;
}

std::string_view SceneView::ref(std::size_t at) const {
  return std::string_view(reinterpret_cast<const char*>(p_ + poolAt_ + rd32(p_ + at)), rd32(p_ + at + 4));
}

bool SceneView::ending() const { return rd32(p_ + 8) == 1; }
std::string_view SceneView::title() const { return ref(52); }
std::string_view SceneView::text() const { return ref(60); }

std::uint32_t SceneView::detailConditionCount(std::uint32_t d) const {
  return rd16(p_ + detailAt_ + kDetailRecord * d + 2);
}
const std::uint8_t* SceneView::detailConditions(std::uint32_t d) const {
  return p_ + condAt_ + 4 * static_cast<std::size_t>(rd16(p_ + detailAt_ + kDetailRecord * d));
}
std::string_view SceneView::detailText(std::uint32_t d) const { return ref(detailAt_ + kDetailRecord * d + 4); }

std::string_view SceneView::actionLabel(std::uint32_t a) const { return ref(actionAt_ + kActionRecord * a); }
std::string_view SceneView::actionText(std::uint32_t a) const { return ref(actionAt_ + kActionRecord * a + 8); }
std::string_view SceneView::actionPrompt(std::uint32_t a) const { return ref(actionAt_ + kActionRecord * a + 16); }
std::string_view SceneView::actionWrongText(std::uint32_t a) const {
  return ref(actionAt_ + kActionRecord * a + 24);
}
std::uint32_t SceneView::actionCount(std::uint32_t a, List e) const {
  return rd16(p_ + actionAt_ + kActionRecord * a + 32 + 4 * static_cast<std::size_t>(e) + 2);
}
const std::uint8_t* SceneView::actionConditions(std::uint32_t a) const {
  return p_ + condAt_ + 4 * static_cast<std::size_t>(rd16(p_ + actionAt_ + kActionRecord * a + 32));
}
const std::uint8_t* SceneView::actionIndices(std::uint32_t a, List e) const {
  const std::size_t first = rd16(p_ + actionAt_ + kActionRecord * a + 32 + 4 * static_cast<std::size_t>(e));
  return p_ + effectAt_ + 2 * first;
}
std::string_view SceneView::actionAnswer(std::uint32_t a, std::uint32_t k) const {
  const std::size_t first = rd16(p_ + actionAt_ + kActionRecord * a + 52);
  return ref(answerAt_ + 8 * (first + k));
}
int SceneView::actionGoto(std::uint32_t a) const {
  const std::uint16_t t = rd16(p_ + actionAt_ + kActionRecord * a + 56);
  return t == kNoIndex16 ? -1 : t;
}
bool SceneView::actionIsPrompt(std::uint32_t a) const { return (p_[actionAt_ + kActionRecord * a + 58] & 1u) != 0; }
std::uint8_t SceneView::actionMaxLength(std::uint32_t a) const { return p_[actionAt_ + kActionRecord * a + 59]; }

Condition SceneView::condition(const std::uint8_t* records, std::uint32_t k) {
  const std::uint8_t* r = records + 4 * static_cast<std::size_t>(k);
  return Condition{r[0], r[1] != 0, rd16(r + 2)};
}
std::uint16_t SceneView::index(const std::uint8_t* indices, std::uint32_t k) {
  return rd16(indices + 2 * static_cast<std::size_t>(k));
}

// ---- WholeImage -------------------------------------------------------------

bool WholeImage::load(Storage& storage, const std::string& path, const Limits& limits, Problem& why) {
  bytes_.clear();
  bytes_.shrink_to_fit();
  ReadResult r = storage.read(path, limits.maxFileBytes);  // the size is checked before reading
  switch (r.status) {
    case ReadResult::Status::Ok:
      break;
    case ReadResult::Status::Missing:
      why = Problem::Missing;
      return false;
    case ReadResult::Status::TooLarge:
      why = Problem::TooLarge;
      return false;
    case ReadResult::Status::Failed:
      why = Problem::Unreadable;
      return false;
  }
  return adopt(std::move(r.data), limits, why);
}

bool WholeImage::adopt(std::string bytes, const Limits& limits, Problem& why) {
  bytes_ = std::move(bytes);
  if (check(limits, why)) {
    return true;
  }
  // A refused package keeps no memory.
  bytes_.clear();
  bytes_.shrink_to_fit();
  global_.clear();
  return false;
}

bool WholeImage::check(const Limits& limits, Problem& why) {
  const std::size_t size = bytes_.size();
  if (size < kHeaderBytes) {
    why = Problem::Truncated;
    return false;
  }
  Header h;
  if (!parseHeader(data(), size, limits, h, why)) {
    return false;
  }
  if (h.fileBytes != size) {
    why = size < h.fileBytes ? Problem::Truncated : Problem::BadHeader;
    return false;
  }
  if (!global_.adopt(h, data() + h.globalOffset, h.globalBytes, why)) {
    return false;
  }
  for (std::uint32_t s = 0; s < h.sceneCount; ++s) {
    const ChunkEntry c = global_.chunk(s);
    if (crcOf(data() + c.offset, c.bytes) != c.crc) {
      why = Problem::BadChunk;
      return false;
    }
    if (!SceneView::check(data() + c.offset, c.bytes, s, global_, why)) {
      return false;
    }
  }
  // The longest save record play can make, as the compiler counts it
  // (package_writer.cpp, worstCaseSaveRecordBytes): every flag an action
  // sets and every item one gives, by name, in the longest scene id, with
  // the record's fixed lines and both ids. Saving copies those names before
  // it checks the record's size (rules.cpp toPortable, save.cpp
  // encodeSaveRecord), and names that share the pool's bytes could
  // otherwise add up to megabytes. The bound is the compiler's exactly, so
  // a package it wouldn't write is refused here, not at the first save.
  // The fixed lines are the encoder's own, at the largest sequence (ids are
  // at most kMaxSaveIdChars, checked by Global::adopt). They are counted
  // before the table below exists, so the two never take memory at once.
  const Counts& counts = global_.counts();
  const std::uint64_t largest = std::numeric_limits<std::uint64_t>::max();
  std::uint64_t record = encodeSaveRecord(largest, global_.adventureId(), global_.roleId(), PortableState{}).size();
  std::vector<std::uint8_t> named(static_cast<std::size_t>(counts.flags) + counts.items, 0);
  std::size_t longestScene = 0;
  for (std::uint32_t s = 0; s < counts.scenes; ++s) {
    longestScene = std::max(longestScene, global_.sceneId(s).size());
    SceneView v;
    scene(s, v);
    for (std::uint32_t a = 0; a < v.actionCount(); ++a) {
      for (const SceneView::List list : {SceneView::List::Set, SceneView::List::Give}) {
        const std::uint8_t* indices = v.actionIndices(a, list);
        for (std::uint32_t k = 0; k < v.actionCount(a, list); ++k) {
          const std::uint16_t i = SceneView::index(indices, k);
          const bool flag = list == SceneView::List::Set;
          std::uint8_t& seen = named[flag ? i : counts.flags + i];
          if (seen == 0) {
            seen = 1;
            record += (flag ? global_.flagName(i) : global_.itemId(i)).size() + 1;  // and a separator
          }
        }
      }
    }
  }
  if (record + longestScene > kMaxSaveRecordBytes) {
    why = Problem::TooLarge;
    return false;
  }
  why = Problem::None;
  return true;
}

bool WholeImage::scene(std::uint32_t i, SceneView& out) const {
  if (i >= global_.counts().scenes) {
    return false;
  }
  const ChunkEntry c = global_.chunk(i);
  out = SceneView(data() + c.offset, c.bytes);
  return true;
}

}  // namespace tandem::detail::pkg

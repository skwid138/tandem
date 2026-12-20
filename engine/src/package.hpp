#pragma once

// The reader of a compiled role package (TPK, container version 2): one
// role's content as the host compiler (platform/host/package_writer.hpp)
// wrote it from the role's TOML. Candidate, not a frozen format; the layout
// and its rules are in docs/content-format.md, "Compiled role packages".
//
// The engine reads a package whole into one block and keeps it for the
// role's life (WholeImage, played through ImageSource in role_source.hpp):
// no TOML parse on the device, so a role costs about its package's size in
// RAM instead of the parse's peak: the package, kept, and while it is
// checked at most 2 bytes a name to find duplicate names and 1 byte a flag
// and item to bound a save (6 KB each at most, one after the other).
//
// A CRC detects damage, not malice: the structural checks are what make a
// damaged or hostile package harmless. Every offset and length is checked in
// 64-bit arithmetic before use, every count before multiplying, and the
// whole package once when it loads, so play never meets a bad byte.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "content.hpp"
#include "tandem/storage.hpp"

namespace tandem::detail::pkg {

enum class Problem : std::uint8_t {
  None,
  Missing,      // no such file
  Unreadable,   // the medium failed or isn't mounted
  Truncated,    // shorter than its header says
  BadMagic,     // not a package
  NewerFormat,  // needs a newer engine: refuse, never guess
  OlderFormat,  // an older container this engine doesn't read: compile it again
  BadHeader,    // header CRC, sizes or offsets
  TooLarge,     // over the engine's limits
  BadGlobal,    // the global section's CRC or contents
  BadChunk,     // a scene chunk's CRC or contents
  Changed,      // a chunk from another compile of the package (digest)
  WrongRole,    // the package is for another adventure, role or start
};
const char* describe(Problem p);

inline constexpr std::uint16_t kContainerVersion = 2;
inline constexpr std::uint16_t kReaderVersion = 2;
inline constexpr std::uint32_t kHeaderBytes = 64;
inline constexpr std::uint16_t kNoIndex16 = 0xFFFF;

// Display budgets, checked with the structure: strings in a package may
// share bytes, so a small package could otherwise make a scene's layout or
// the inventory build megabytes of text. A scene's text (title, text,
// details, labels, results, prompts, answers) and all item texts together
// are bounded; the compiler refuses content over either.
inline constexpr std::uint32_t kMaxSceneTextBytes = 32u << 10;
inline constexpr std::uint32_t kMaxItemTextBytes = 32u << 10;

// What a reader accepts, checked before anything is allocated, so a hostile
// header can't make it reserve memory. The defaults are the device's
// (content.hpp, kMaxPackageBytes); the compiler checks every package it
// writes against the same values.
struct Limits {
  std::uint32_t maxFileBytes = static_cast<std::uint32_t>(kMaxPackageBytes);
  std::uint32_t maxScenes = 4096;
};

struct Header {
  std::uint16_t containerVersion = 0;
  std::uint16_t minReader = 0;
  std::uint16_t authoringFormat = 0;
  std::uint32_t fileBytes = 0;
  std::uint32_t globalOffset = 0;
  std::uint32_t globalBytes = 0;
  std::uint32_t globalCrc = 0;
  std::uint32_t sceneCount = 0;
  std::uint32_t maxChunk = 0;
  std::uint8_t digest[8] = {};
};

bool parseHeader(const std::uint8_t* p, std::size_t n, const Limits& limits, Header& out, Problem& why);

struct Counts {
  std::uint32_t scenes = 0, items = 0, flags = 0, start = 0, stringBytes = 0;
};

struct ChunkEntry {
  std::uint32_t offset = 0, bytes = 0, crc = 0;
};

// The global section: the role's identity, the scene index, items and flag
// names. A view into bytes the caller keeps (a WholeImage's).
class Global {
 public:
  Global() = default;
  // A copy would point into the original's bytes.
  Global(const Global&) = delete;
  Global& operator=(const Global&) = delete;
  // Checks a global section; `bytes` must outlive this.
  bool adopt(const Header& header, const std::uint8_t* bytes, std::size_t n, Problem& why);
  // Points at nothing again.
  void clear();

  const Header& header() const { return header_; }
  const Counts& counts() const { return counts_; }
  std::string_view adventureId() const;
  std::string_view roleId() const;
  std::string_view sceneId(std::uint32_t i) const;
  ChunkEntry chunk(std::uint32_t i) const;
  std::string_view itemId(std::uint32_t i) const;
  std::string_view itemName(std::uint32_t i) const;
  std::string_view itemDescription(std::uint32_t i) const;
  std::string_view flagName(std::uint32_t i) const;
  int findScene(std::string_view id) const;
  int findItem(std::string_view id) const;
  int findFlag(std::string_view name) const;

 private:
  bool check(Problem& why);
  std::string_view ref(std::size_t at) const;

  Header header_;
  Counts counts_;
  const std::uint8_t* bytes_ = nullptr;
  std::size_t size_ = 0;
  std::size_t index_ = 0, items_ = 0, flags_ = 0, pool_ = 0;
};

struct Condition {
  std::uint8_t kind = 0;  // 0 flag, 1 item
  bool negated = false;
  std::uint16_t index = 0;
};

// A view of one checked scene chunk. Valid while the bytes it points into
// are unchanged.
class SceneView {
 public:
  // Checks every count, ref and index in the chunk against itself and the
  // global section. Only a chunk that passes may be viewed.
  static bool check(const std::uint8_t* p, std::size_t n, std::uint32_t sceneIndex, const Global& global,
                    Problem& why);
  SceneView() = default;
  SceneView(const std::uint8_t* p, std::size_t n);

  bool ending() const;
  std::string_view title() const;
  std::string_view text() const;
  std::uint32_t detailCount() const { return details_; }
  std::uint32_t actionCount() const { return actions_; }

  std::uint32_t detailConditionCount(std::uint32_t d) const;
  const std::uint8_t* detailConditions(std::uint32_t d) const;  // 4-byte records
  std::string_view detailText(std::uint32_t d) const;

  enum class List : std::uint8_t { Conditions = 0, Clear, Set, Take, Give, Answers };
  std::string_view actionLabel(std::uint32_t a) const;
  std::string_view actionText(std::uint32_t a) const;
  std::string_view actionPrompt(std::uint32_t a) const;
  std::string_view actionWrongText(std::uint32_t a) const;
  std::uint32_t actionCount(std::uint32_t a, List e) const;
  const std::uint8_t* actionConditions(std::uint32_t a) const;       // 4-byte records
  const std::uint8_t* actionIndices(std::uint32_t a, List e) const;  // u16 each, Clear..Give
  std::string_view actionAnswer(std::uint32_t a, std::uint32_t k) const;
  int actionGoto(std::uint32_t a) const;  // -1: none
  bool actionIsPrompt(std::uint32_t a) const;
  std::uint8_t actionMaxLength(std::uint32_t a) const;

  static Condition condition(const std::uint8_t* records, std::uint32_t k);
  static std::uint16_t index(const std::uint8_t* indices, std::uint32_t k);

 private:
  std::string_view ref(std::size_t at) const;
  const std::uint8_t* p_ = nullptr;
  std::uint32_t details_ = 0, actions_ = 0;
  std::size_t detailAt_ = 0, actionAt_ = 0, condAt_ = 0, effectAt_ = 0, answerAt_ = 0, poolAt_ = 0;
};

// The whole package in one block, read through today's whole-file read and
// checked once, every chunk included, before any of it is used.
class WholeImage {
 public:
  WholeImage() = default;
  // Its views point into its own buffer: neither copied nor moved.
  WholeImage(const WholeImage&) = delete;
  WholeImage& operator=(const WholeImage&) = delete;
  bool load(Storage& storage, const std::string& path, const Limits& limits, Problem& why);
  // The same for bytes already in memory (the compiler's self-check).
  bool adopt(std::string bytes, const Limits& limits, Problem& why);
  const Global& global() const { return global_; }
  bool scene(std::uint32_t i, SceneView& out) const;  // false out of range
  // The block the image keeps while the role is played.
  std::size_t residentBytes() const { return bytes_.capacity(); }

 private:
  bool check(const Limits& limits, Problem& why);
  const std::uint8_t* data() const { return reinterpret_cast<const std::uint8_t*>(bytes_.data()); }
  std::string bytes_;
  Global global_;
};

}  // namespace tandem::detail::pkg

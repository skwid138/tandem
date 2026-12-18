#pragma once

// The engine's compact, parsed form of an adventure (docs/content-format.md).
// The loader copies what it needs out of the toml++ tree and drops the tree;
// all display strings are stored already normalized (text.hpp).

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tandem::detail {

inline constexpr std::uint32_t kDefaultTextSpeed = 60;
// Anything faster reveals a whole screen within a millisecond; the cap keeps
// the typewriter arithmetic far from overflow.
inline constexpr std::uint32_t kMaxTextSpeed = 100000;
inline constexpr std::uint8_t kDefaultMaxLength = 24;
inline constexpr std::uint8_t kMaxMaxLength = 32;
// The prompt's input line holds this many characters, spaces included;
// max_length limits only the others (spec, "max_length").
inline constexpr std::size_t kMaxInputChars = 32;

// Display length limits, measured on the normalized text (spec, "Text",
// "Lengths"). Each keeps its line, or a prompt's input line, on screen.
inline constexpr std::size_t kMaxTitleChars = 38;  // adventure and scene titles
// An adventure's id names its save directory and a role's id its save files
// (ADR-0004), and both go into every save record: capped so a path stays
// within FAT's 255-byte names and a record within kMaxSaveRecordBytes.
inline constexpr std::size_t kMaxSaveIdChars = 32;
inline constexpr std::size_t kMaxRoleNameChars = 30;
inline constexpr std::size_t kMaxRoleDescriptionChars = 160;
inline constexpr std::size_t kMaxItemNameChars = 30;
inline constexpr std::size_t kMaxLabelChars = 36;
inline constexpr std::size_t kMaxPromptChars = 120;
inline constexpr const char* kDefaultWrongText = "Nothing happens.";
inline constexpr int kSupportedFormat = 1;

// File size limits (docs/content-format.md, "Size limits"). Storage::read
// checks them before reading: parsing needs several times a file's size in
// RAM, and on the device running out of memory aborts.
inline constexpr std::size_t kMaxAdventureFileBytes = 8192;
inline constexpr std::size_t kMaxRoleFileBytes = 24576;
inline constexpr std::size_t kMaxWalkthroughFileBytes = 65536;

// How many keys, tables and array values a file may hold, counted before
// parsing (countTomlValues). The parse tree costs about 6x a realistic
// file's size, but up to 35x for a file of tiny values (`k=1` lines, long
// arrays): 830 KB for 24 KB on the desktop (review round 1, S2). Realistic
// role files hold 24-30 of these per KB, so a full 24 KB file needs about
// 700; the budget allows twice that and caps a hostile file's parse near a
// realistic file's. [HW: confirm against the device's heap.]
inline constexpr std::size_t kMaxAdventureValues = 512;
inline constexpr std::size_t kMaxRoleValues = 1536;
inline constexpr std::size_t kMaxWalkthroughValues = 8192;

// A compiled role package (package.hpp) is read whole and kept, in one
// block, for as long as its role is played: no parse, so its size is what
// it costs. The cap is that block's. It is a precaution until the device's
// largest free block is measured: room for the package of a role file at
// the TOML limit, which compiles to about its own size or less (the
// reference roles' packages are smaller than their TOML), with margin
// (docs/content-format.md, "Compiled role packages"). [HW: set from the
// measured largest free block after mount and after play.]
inline constexpr std::size_t kMaxPackageBytes = 32768;
// What the host compiler accepts as a role's TOML: the device never parses
// it, so the package's cap is what binds. Twice the device's TOML limits
// bound the compiler's own parse on the host.
inline constexpr std::size_t kMaxCompiledRoleFileBytes = 2 * kMaxRoleFileBytes;
inline constexpr std::size_t kMaxCompiledRoleValues = 2 * kMaxRoleValues;

struct Condition {
  enum class Kind : std::uint8_t { Flag, Item };
  Kind kind = Kind::Flag;
  bool negated = false;
  // Into RoleContent::flags or RoleContent::items.
  std::uint16_t index = 0;
};

struct Detail {
  std::vector<Condition> showIf;
  std::string text;
};

struct Action {
  std::string label;
  std::vector<Condition> showIf;
  std::string text;  // empty: nothing to show
  std::vector<std::uint16_t> clear;
  std::vector<std::uint16_t> set;
  std::vector<std::uint16_t> take;
  std::vector<std::uint16_t> give;
  int gotoScene = -1;  // index into RoleContent::scenes, or -1

  bool isPrompt = false;
  std::string prompt;
  std::vector<std::string> answers;  // normalizeAnswer() form
  std::uint8_t maxLength = kDefaultMaxLength;
  std::string wrongText;
};

struct Scene {
  std::string id;
  std::string title;
  std::string text;
  bool ending = false;
  std::vector<Detail> details;
  std::vector<Action> actions;
};

struct Item {
  std::string id;
  std::string name;
  std::string description;
};

// One role's file. Indices are stable for the lifetime of the content.
struct RoleContent {
  std::vector<Item> items;    // in file order: the inventory shows them so
  std::vector<Scene> scenes;  // in file order
  // Every flag the file mentions (conditions, set, clear), in first-use order.
  // Flags need no declaration; a flag that only a save mentions is kept
  // separately (RoleState::extraFlags).
  std::vector<std::string> flags;
  std::uint16_t start = 0;

  int findScene(std::string_view id) const;
  int findItem(std::string_view id) const;
  int findFlag(std::string_view name) const;
};

struct RoleInfo {
  std::string id;
  std::string name;
  std::string description;
  std::string start;  // a scene id in the role's file
  std::string file;   // a plain file name next to adventure.toml
};

struct Adventure {
  std::string dir;  // the adventure's directory inside the content storage
  std::string id;
  std::string title;
  std::uint32_t textSpeed = kDefaultTextSpeed;
  std::vector<RoleInfo> roles;

  int findRole(std::string_view id) const;
};

}  // namespace tandem::detail

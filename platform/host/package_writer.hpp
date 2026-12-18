#pragma once

// The host compiler of role packages: one role's TOML, read by the engine's
// own loader, written as the compiled package the engine reads with
// Game::Options::compiledRoles (engine/src/package.hpp). Host only: the
// device carries packages, never this code. TOML stays the authoring format;
// a package is a build product, made again from the TOML whenever it changes.
//
// The text rules (normalization, answers, references, flag order) exist once,
// in the engine's loader; this file only serializes what the loader built.
// The output is a pure function of the loaded content and adventure.toml's
// ids: the same content always gives the same bytes, whatever the TOML's
// formatting, so a package can be rebuilt and compared byte for byte.
//
// Before it hands a package out, compileRole() checks, with the same values
// and the same code the device uses, everything the device would refuse
// (the package's size and display budgets, the reader's every structural
// check) and the worst-case save record (the engine's own encoder against
// its 4,096-byte limit, the validator's rule). Then it reads the package
// back through the device's reader and compares every field the rules and
// the screens read with the TOML model: a package that would play
// differently from its TOML is never written.
//
// Layout (little-endian; every offset from the start of the file):
//
//   Header, 64 bytes
//      0  8  magic "TNDMPKG\0"
//      8  2  container version (2)      10  2  oldest reader (2)
//     12  2  authoring format (adventure.toml `format`)
//     14  2  header size (64)           16  4  file size
//     20  4  global section offset      24  4  its size     28  4  its CRC-32
//     32  4  scene count                36  4  largest chunk
//     40  8  package digest: FNV-1a 64 of the whole package with the digest
//            and every CRC field zero (identity of the content)
//     48 12  reserved, 0                60  4  CRC-32 of bytes 0..59
//
//   Global section
//      counts: scenes, items, flags, start scene, string bytes (5 x u32)
//      adventure id ref, role id ref (2 x 8): checked against adventure.toml
//      scene index, 20 bytes each: id ref (8), chunk offset, size, CRC-32
//      items, 24 bytes each: id, name, description refs
//      flags, 8 bytes each: name ref, in the engine's first-use order
//      string pool (deduplicated)
//
//   Scene chunk, one per scene, in index order
//      magic "SCN2", scene index, ending (u32 0/1), package digest (8)
//      counts: details, actions, conditions, effect indices, answers,
//        records, record bytes, string bytes (8 x u32)
//      title ref, text ref
//      details, 12 bytes: conditions (u16 first, u16 count), text ref
//      actions, 64 bytes: label, text, prompt, wrong-text refs (4 x 8);
//        conditions, clear, set, take, give, answers (6 x (u16 first, u16
//        count)); goto (u16, 0xFFFF none); flags (u8, bit 0 prompt); max
//        length (u8); record (u16, 0xFFFF none); reserved (u16, 0)
//      conditions, 4 bytes: kind (u8: 0 flag, 1 item), negated (u8), index (u16)
//      effect indices, u16 each, padded to 4 bytes
//      answers, 8 bytes each: refs
//      records: none yet (the section is reserved for later record types)
//      string pool (this scene's text, deduplicated)
//
//   A string ref is (u32 offset into its pool, u32 length); an empty
//   string is (0, 0). Display strings are stored as the engine's loader
//   normalized them, answers in normalizeAnswer() form.

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "content.hpp"
#include "loader.hpp"
#include "tandem/storage.hpp"

namespace tandem::host {

// What compileRole measured, for authors and for the memory budget.
struct PackageStats {
  std::size_t sourceBytes = 0;     // the role's TOML file
  std::size_t packageBytes = 0;    // the package: the block the device keeps
  std::size_t globalBytes = 0;     // its global section
  std::size_t largestChunk = 0;    // its largest scene chunk
  std::size_t scenes = 0, items = 0, flags = 0;
  std::size_t saveRecordBytes = 0;  // the worst-case save record
};

// The TOML limits compileRole loads a role with (content.hpp): the device
// never parses it, so the package's own limit is what binds.
inline detail::RoleLimits compiledRoleLimits() {
  return detail::RoleLimits{detail::kMaxCompiledRoleFileBytes, detail::kMaxCompiledRoleValues};
}

// The package for one loaded role of `adventure`. No checks: compileRole
// is the one way to make a package to play.
std::string writePackage(const detail::Adventure& adventure, const detail::RoleInfo& info,
                         const detail::RoleContent& role);

// The bytes of the largest save record play of this role can make: every
// flag its actions set and every item they give held at once, in its longest
// scene id, at the largest sequence, as the engine's encoder writes it.
std::size_t worstCaseSaveRecordBytes(const detail::Adventure& adventure, const detail::RoleInfo& info,
                                     const detail::RoleContent& role);

// Loads <dir>/adventure.toml and the role `roleId` from `storage` with the
// engine's own loader, writes its package and checks it (above). False, with
// a message for the author in `error` (the loader's, or what the device
// would refuse), and no package.
bool compileRole(Storage& storage, const std::string& dir, const std::string& roleId, std::string& package,
                 std::string& error, PackageStats* stats = nullptr,
                 const detail::RoleLimits& limits = compiledRoleLimits());

// One role of an adventure, compiled: what the headless `compile` command
// stages for the device and records for provenance.
struct CompiledRole {
  std::string id;
  std::string sourceFile;   // "<stem>.toml", as adventure.toml names it
  std::string packageFile;  // "<stem>.tpk", beside it on the device
  std::string source;       // the TOML's bytes
  std::string package;
  PackageStats stats;
};

// Reads each file of the storage it wraps once, and answers later reads of
// it from that copy: a compile and the record of what it compiled (the
// sources' SHA-256s, the authoring loop's cache key) see the same bytes even
// if a file changes meanwhile. Writes nothing.
class ReadOnce final : public Storage {
 public:
  explicit ReadOnce(Storage& from) : from_(from) {}
  ReadResult read(const std::string& path, std::size_t maxBytes) override;
  bool write(const std::string&, const std::string&) override { return false; }

 private:
  struct Read {
    ReadResult result;
    std::size_t maxBytes = 0;
  };
  Storage& from_;
  std::map<std::string, Read> files_;
};

// The role whose package is `packageFile` ("<stem>.tpk"), or null.
const detail::RoleInfo* roleForPackage(const detail::Adventure& adventure, const std::string& packageFile);

// False, with a message naming both roles, when two roles of <dir> would be
// staged as the same package: FAT doesn't tell names apart by case, and
// "a" and "a.toml" both stage as "a.tpk".
bool packageNamesDistinct(const detail::Adventure& adventure, const std::string& dir, std::string& error);

// Every role of <dir>, compiled with compileRole, in adventure.toml's order,
// and adventure.toml's own bytes (the device reads it as TOML). All or
// nothing: false, with the first failing role's message, and no roles.
bool compileAdventure(Storage& storage, const std::string& dir, std::string& adventureToml,
                      std::vector<CompiledRole>& roles, std::string& error,
                      const detail::RoleLimits& limits = compiledRoleLimits());

// The checks compileRole applies to a written package, `source` naming the
// role's TOML file in messages.
bool checkPackage(const std::string& package, const detail::Adventure& adventure, const detail::RoleInfo& info,
                  const detail::RoleContent& role, const std::string& source, std::string& error);

}  // namespace tandem::host

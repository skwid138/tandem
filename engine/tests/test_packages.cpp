// Compiled role packages: the host compiler (platform/host/package_writer),
// the engine's reader (src/package.hpp) and Game playing a role from its
// package (Game::Options::compiledRoles). The rest of the suite also runs
// against packages (TANDEM_ROLE_SOURCE=package); these are the tests only
// packages need.

#include <doctest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "compiling_storage.hpp"
#include "loader.hpp"
#include "package.hpp"
#include "package_writer.hpp"
#include "save.hpp"
#include "sha256.hpp"
#include "source_comparison.hpp"
#include "support.hpp"
#include "tandem/game.hpp"
#include "text.hpp"

using namespace tandem;
using namespace tandem::test;
using detail::pkg::Problem;

namespace {

std::string compiledFrom(const std::map<std::string, std::string>& files, const std::string& tpkPath,
                         std::string* error = nullptr) {
  FilesView view(files);
  std::string package;
  std::string why;
  if (!host::compilePackageAt(view, tpkPath, package, why)) {
    package.clear();
  }
  if (error != nullptr) {
    *error = why;
  }
  return package;
}

Problem adoptProblem(const std::string& package, const detail::pkg::Limits& limits = detail::pkg::Limits{}) {
  detail::pkg::WholeImage image;
  Problem why = Problem::None;
  image.adopt(package, limits, why);
  return why;
}

std::uint32_t le32(const std::string& b, std::size_t at) {
  return static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[at])) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[at + 1])) << 8) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[at + 2])) << 16) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[at + 3])) << 24);
}
void put16(std::string& b, std::size_t at, std::uint32_t v) {
  b[at] = static_cast<char>(v);
  b[at + 1] = static_cast<char>(v >> 8);
}
void put32(std::string& b, std::size_t at, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    b[at + static_cast<std::size_t>(i)] = static_cast<char>(v >> (8 * i));
  }
}

// Every CRC made right again after an edit, so only the structural checks
// stand between the edit and the engine (a CRC detects damage, not malice).
// An edit may have damaged the fields it follows: what lies outside the
// package is left alone, for the reader to refuse.
void recrc(std::string& b) {
  const auto fits = [&b](std::uint64_t at, std::uint64_t n) { return at <= b.size() && n <= b.size() - at; };
  const std::uint64_t g = le32(b, 20);
  const std::uint64_t gBytes = le32(b, 24);
  if (fits(g, 4)) {
    for (std::uint64_t s = 0; s < le32(b, g) && fits(g + 36 + 20 * s, 20); ++s) {
      const std::size_t e = g + 36 + 20 * s;
      if (fits(le32(b, e + 8), le32(b, e + 12))) {
        put32(b, e + 16, detail::crc32(std::string_view(b.data() + le32(b, e + 8), le32(b, e + 12))));
      }
    }
  }
  if (fits(g, gBytes)) {
    put32(b, 28, detail::crc32(std::string_view(b.data() + g, gBytes)));
  }
  put32(b, 60, detail::crc32(std::string_view(b.data(), 60)));
}

// Where scene `s`'s chunk starts.
std::size_t chunkAt(const std::string& b, std::size_t s) { return le32(b, le32(b, 20) + 36 + 20 * s + 8); }

// Reads everything a player could be shown or the rules could use, so the
// sanitizers see any view that reaches outside the package.
std::size_t touchAll(const detail::pkg::WholeImage& image) {
  std::size_t n = 0;
  const detail::pkg::Global& g = image.global();
  for (std::uint32_t i = 0; i < g.counts().items; ++i) {
    n += g.itemId(i).size() + g.itemName(i).size() + g.itemDescription(i).size();
  }
  for (std::uint32_t i = 0; i < g.counts().flags; ++i) {
    n += g.flagName(i).size();
  }
  for (std::uint32_t s = 0; s < g.counts().scenes; ++s) {
    detail::pkg::SceneView v;
    REQUIRE(image.scene(s, v));
    const detail::SceneRef r(v);
    n += g.sceneId(s).size() + r.title().size() + r.text().size();
    for (std::size_t d = 0; d < r.detailCount(); ++d) {
      n += r.detailText(d).size() + r.detailShowIf(d).size();
      for (std::size_t k = 0; k < r.detailShowIf(d).size(); ++k) {
        n += r.detailShowIf(d)[k].index;
      }
    }
    for (std::size_t a = 0; a < r.actionCount(); ++a) {
      const detail::ActionRef x = r.action(a);
      n += x.label().size() + x.text().size() + x.prompt().size() + x.wrongText().size();
      for (const detail::IndexList& l : {x.clear(), x.set(), x.take(), x.give()}) {
        for (std::size_t k = 0; k < l.size(); ++k) {
          n += l[k];
        }
      }
      for (std::size_t k = 0; k < x.showIf().size(); ++k) {
        n += x.showIf()[k].index;
      }
      for (std::size_t k = 0; k < x.answerCount(); ++k) {
        n += x.answer(k).size();
      }
    }
  }
  return n;
}

// content/<dir>'s adventure.toml and role files, copied into memory.
MemoryStorage referenceContent(const char* dir, detail::Adventure& adventure) {
  host::HostStorage disk(TANDEM_CONTENT_DIR);
  MemoryStorage content;
  std::string error;
  REQUIRE(detail::loadAdventure(disk, dir, adventure, error));
  content.files[std::string(dir) + "/adventure.toml"] = disk.read(std::string(dir) + "/adventure.toml", 1 << 16).data;
  for (const detail::RoleInfo& r : adventure.roles) {
    const std::string path = std::string(dir) + "/" + r.file;
    content.files[path] = disk.read(path, 1 << 16).data;
  }
  return content;
}

const struct {
  const char* dir;
  const char* role;
} kReferenceRoles[] = {{"example", "archivist"}, {"example", "gardener"}, {"lighthouse", "keeper"}, {"lighthouse", "pilot"}};

Game::Options compiled(const std::string& dir, const std::string& role) {
  Game::Options o{dir, role};
  o.compiledRoles = true;
  return o;
}

}  // namespace

// ---- the compiler -------------------------------------------------------------

TEST_CASE("packages: every reference role compiles, the same bytes every time, within the device's limit") {
  for (const auto& r : kReferenceRoles) {
    CAPTURE(r.dir);
    CAPTURE(r.role);
    detail::Adventure adventure;
    MemoryStorage content = referenceContent(r.dir, adventure);
    FilesView view(content.files);
    std::string first;
    std::string again;
    std::string error;
    host::PackageStats stats;
    REQUIRE(host::compileRole(view, r.dir, r.role, first, error, &stats));
    REQUIRE(host::compileRole(view, r.dir, r.role, again, error));
    CHECK(first == again);
    CHECK(stats.packageBytes == first.size());
    CHECK(stats.packageBytes <= detail::kMaxPackageBytes);
    CHECK(stats.largestChunk <= stats.packageBytes);
    CHECK(stats.globalBytes < stats.packageBytes);
    CHECK(stats.scenes > 0);
    CHECK(stats.saveRecordBytes > 0);
    CHECK(stats.saveRecordBytes <= detail::kMaxSaveRecordBytes);
    CHECK(adoptProblem(first) == Problem::None);
  }
}

TEST_CASE("packages: reformatting the TOML without changing its content gives the same package") {
  MemoryStorage plain = miniContent();
  // Comments, blank lines, literal strings, an inline table for the item and
  // spacing: the loader builds the same content, so the bytes are the same.
  const std::string reformatted = R"(# a comment
[items]
lamp = { name = 'Lamp', description = "Bright." }

[scenes.hall]
title   = 'Hall'
text = """
A hall."""

[[scenes.hall.actions]]
label = "Take the lamp"   # the first action
show_if = [ "!has:lamp" ]
text = "You take the lamp."
give = ["lamp"]

[[scenes.hall.actions]]
label = "Open the door"
prompt = "Say the word."
answers = ["open"]
set = ["door_open"]
goto = "out"

[scenes.out]
title = "Outside"
text = "Fresh air."
ending = true
)";
  MemoryStorage other = miniContent(kMiniAdventure, reformatted);
  const std::string a = compiledFrom(plain.files, "mini/solo.tpk");
  const std::string b = compiledFrom(other.files, "mini/solo.tpk");
  REQUIRE_FALSE(a.empty());
  CHECK(a == b);
  // A change a player would see changes the package.
  MemoryStorage changed = miniContent(kMiniAdventure, replaced(kMiniRole, "A hall.", "A long hall."));
  CHECK(compiledFrom(changed.files, "mini/solo.tpk") != a);
}

TEST_CASE("packages: the compiler refuses a role over the package limit, naming its size and the limit") {
  // Ten scenes of unique text: within the compiler's TOML limits and every
  // scene's display budget, but over the device's package limit.
  std::string role;
  for (int s = 0; s < 10; ++s) {
    role += "[scenes.s" + std::to_string(s) + "]\ntitle = \"Scene\"\ntext = \"";
    for (int w = 0; w < 600; ++w) {
      role += (w == 0 ? "w" : " w") + std::to_string(s * 1000 + w);
    }
    role += "\"\n";
    role += s < 9 ? "[[scenes.s" + std::to_string(s) + ".actions]]\nlabel = \"On\"\ngoto = \"s" +
                        std::to_string(s + 1) + "\"\n\n"
                  : "ending = true\n";
  }
  MemoryStorage content =
      miniContent(replaced(kMiniAdventure, "start = \"hall\"", "start = \"s0\""), role);
  REQUIRE(role.size() > detail::kMaxPackageBytes);
  REQUIRE(role.size() <= detail::kMaxCompiledRoleFileBytes);
  std::string error;
  CHECK(compiledFrom(content.files, "mini/solo.tpk", &error).empty());
  CAPTURE(error);
  CHECK(error.rfind("mini/solo.toml: the role compiles to a package of ", 0) == 0);
  CHECK(error.find("more than the 32768 a role package may take on the device") != std::string::npos);
}

TEST_CASE("packages: a role over the device's TOML limit plays from its package when the package fits") {
  // The device never parses a compiled role, so its TOML may be larger than
  // the TOML path allows; the package's own limit binds instead.
  if (readsPackages()) {
    return;  // the hook would read the package for the TOML game below too
  }
  const std::string role = std::string(kMiniRole) + "\n# " + std::string(detail::kMaxRoleFileBytes, 'c') + "\n";
  MemoryStorage content = miniContent(kMiniAdventure, role);
  MemoryStorage saves;
  {
    Game toml(content, saves, Game::Options{"mini", "solo"});
    CHECK(toml.snapshot().screen == "error");
    CHECK(toml.snapshot().error.find("larger than 24576 bytes") != std::string::npos);
  }
  Game g(content, saves, compiled("mini", "solo"));
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
}

TEST_CASE("packages: the compiler refuses a role whose largest save can't fit, as the validator does") {
  std::string flags;
  for (int i = 0; i < 150; ++i) {
    flags += std::string(flags.empty() ? "" : ", ") + "\"flag_with_a_rather_long_name_" + std::to_string(100 + i) + "\"";
  }
  MemoryStorage content = miniContent(
      kMiniAdventure, replaced(kMiniRole, "set = [\"door_open\"]", "set = [\"door_open\", " + flags + "]"));
  std::string error;
  CHECK(compiledFrom(content.files, "mini/solo.tpk", &error).empty());
  CAPTURE(error);
  CHECK(error.rfind("mini/solo.toml: with every flag its actions set and every item they give held at once", 0) ==
        0);
  CHECK(error.find("more than the 4096 a save can hold") != std::string::npos);
  // Flags only read or cleared can't reach a record: they don't count.
  MemoryStorage read = miniContent(
      kMiniAdventure, replaced(kMiniRole, "show_if = [\"!has:lamp\"]", "show_if = [\"!has:lamp\", \"!" +
                                                                           std::string(3000, 'q') + "\"]"));
  CHECK_FALSE(compiledFrom(read.files, "mini/solo.tpk").empty());
}

TEST_CASE("packages: the worst-case save record is the encoder's bytes for every set flag and given item") {
  detail::Adventure adventure;
  MemoryStorage content = referenceContent("example", adventure);
  detail::RoleContent role;
  std::string error;
  REQUIRE(detail::loadRole(content, adventure, adventure.roles[0], role, error));
  detail::PortableState worst;
  std::string longest;
  for (const detail::Scene& s : role.scenes) {
    longest = s.id.size() > longest.size() ? s.id : longest;
    for (const detail::Action& a : s.actions) {
      for (std::uint16_t f : a.set) {
        worst.flags.push_back(role.flags[f]);
      }
      for (std::uint16_t i : a.give) {
        worst.items.push_back(role.items[i].id);
      }
    }
  }
  std::sort(worst.flags.begin(), worst.flags.end());
  worst.flags.erase(std::unique(worst.flags.begin(), worst.flags.end()), worst.flags.end());
  std::sort(worst.items.begin(), worst.items.end());
  worst.items.erase(std::unique(worst.items.begin(), worst.items.end()), worst.items.end());
  worst.scene = longest;
  const std::size_t bytes = host::worstCaseSaveRecordBytes(adventure, adventure.roles[0], role);
  CHECK(bytes == detail::encodeSaveRecord(18446744073709551615ull, adventure.id, adventure.roles[0].id, worst).size());
  CHECK_FALSE(worst.flags.empty());
}

namespace {

// A one-scene role naming `flags`, its one action setting `set`.
struct MiniModel {
  detail::Adventure adventure;
  detail::RoleInfo info;
  detail::RoleContent role;
};

MiniModel miniModel(const std::vector<std::string>& flags, const std::vector<std::uint16_t>& set,
                    const std::string& adventureId = "mini", const std::string& roleId = "solo") {
  MiniModel m;
  m.adventure.id = adventureId;
  m.info.id = roleId;
  m.info.start = "hall";
  detail::Scene scene;
  scene.id = "hall";
  scene.title = "Hall";
  scene.text = "A hall.";
  detail::Action pull;
  pull.label = "Pull the lever";
  pull.set = set;
  scene.actions.push_back(pull);
  m.role.scenes.push_back(scene);
  m.role.flags = flags;
  return m;
}

// That role as the writer lays it out (the compiler would refuse some of
// these; the reader is what's tested).
std::string packageOf(const MiniModel& m) { return host::writePackage(m.adventure, m.info, m.role); }

std::string packageWithFlags(const std::vector<std::string>& flags, const std::vector<std::uint16_t>& set) {
  return packageOf(miniModel(flags, set));
}

// Flag `i`'s entry in the global section: its name's pool offset, then length.
std::size_t flagEntry(const std::string& b, std::size_t i) {
  const std::size_t g = le32(b, 20);
  return g + 36 + 20 * le32(b, g) + 24 * le32(b, g + 4) + 8 * i;
}

// Points flag `i` at the suffix of flag 0's name that starts `skip` bytes in.
void suffixOfFirst(std::string& b, std::size_t i, std::uint32_t skip) {
  put32(b, flagEntry(b, i), le32(b, flagEntry(b, 0)) + skip);
  put32(b, flagEntry(b, i) + 4, le32(b, flagEntry(b, 0) + 4) - skip);
}

}  // namespace

TEST_CASE("packages: ids that share bytes can't add up to more than a compiled role's TOML") {
  // Ids are written out in the TOML, so a role's ids are fewer bytes than
  // its file. In a package three suffixes of one run share it: 16 KB of
  // pool, 48 KB of names, each distinct.
  const std::string run(16384, 'a');
  std::string b = packageWithFlags({run, "b", "c"}, {});
  REQUIRE(adoptProblem(b) == Problem::None);
  suffixOfFirst(b, 1, 1);
  suffixOfFirst(b, 2, 3);
  recrc(b);
  // 16,384 + 16,383 + 16,381 + "hall": exactly the 49,152-byte limit.
  CHECK(adoptProblem(b) == Problem::None);
  suffixOfFirst(b, 2, 2);
  recrc(b);
  CHECK(adoptProblem(b) == Problem::TooLarge);  // one byte over
}

TEST_CASE("packages: the names a save copies are bounded, even when they share bytes") {
  // Saving copies the name of every flag set and every item held before it
  // checks the record's size; the reader bounds what play could set or give.
  // Four names set by one action, sharing one 2 KB run: 8 KB to copy.
  std::string b = packageWithFlags({std::string(2000, 'a'), "b", "c", "d"}, {0, 1, 2, 3});
  REQUIRE(adoptProblem(b) == Problem::None);
  for (std::uint32_t i = 1; i < 4; ++i) {
    suffixOfFirst(b, i, i);
  }
  recrc(b);
  CHECK(adoptProblem(b) == Problem::TooLarge);
  // The same names, set by nothing: no save holds them.
  std::string unset = packageWithFlags({std::string(2000, 'a'), "b", "c", "d"}, {});
  for (std::uint32_t i = 1; i < 4; ++i) {
    suffixOfFirst(unset, i, i);
  }
  recrc(unset);
  CHECK(adoptProblem(unset) == Problem::None);
}

TEST_CASE("packages: the reader refuses a role whose largest save can't fit exactly where the compiler does") {
  // Both count the encoder's bytes: the record's fixed lines, both ids, the
  // longest scene id, and every flag set and item given. A package the
  // compiler wouldn't write is refused on loading, not at the first save.
  const auto worst = [](const MiniModel& m) { return host::worstCaseSaveRecordBytes(m.adventure, m.info, m.role); };
  const std::size_t room = detail::kMaxSaveRecordBytes - worst(miniModel({"a"}, {0})) + 1;
  const MiniModel fits = miniModel({std::string(room, 'a')}, {0});
  REQUIRE(worst(fits) == detail::kMaxSaveRecordBytes);
  CHECK(adoptProblem(packageOf(fits)) == Problem::None);
  const MiniModel over = miniModel({std::string(room + 1, 'a')}, {0});
  REQUIRE(worst(over) == detail::kMaxSaveRecordBytes + 1);
  CHECK(adoptProblem(packageOf(over)) == Problem::TooLarge);
  // The ids count: the same flag is a byte too many with a longer
  // adventure id, or a longer role id.
  const MiniModel adventure = miniModel({std::string(room, 'a')}, {0}, "minim");
  REQUIRE(worst(adventure) == detail::kMaxSaveRecordBytes + 1);
  CHECK(adoptProblem(packageOf(adventure)) == Problem::TooLarge);
  const MiniModel role = miniModel({std::string(room, 'a')}, {0}, "mini", "solos");
  REQUIRE(worst(role) == detail::kMaxSaveRecordBytes + 1);
  CHECK(adoptProblem(packageOf(role)) == Problem::TooLarge);
  // A byte off the flag's name makes room for the longer id again.
  CHECK(adoptProblem(packageOf(miniModel({std::string(room - 1, 'a')}, {0}, "minim"))) == Problem::None);
  // A flag nothing sets is in no record.
  CHECK(adoptProblem(packageOf(miniModel({std::string(room + 1, 'a')}, {}))) == Problem::None);
}

TEST_CASE("packages: the reader's save bound counts given items, each name once, and the longest scene") {
  const auto worst = [](const MiniModel& m) { return host::worstCaseSaveRecordBytes(m.adventure, m.info, m.role); };
  const auto problem = [](const MiniModel& m) { return adoptProblem(packageOf(m)); };
  detail::Action push;
  push.label = "Push the lever";

  SUBCASE("an item an action gives") {
    const auto given = [](std::size_t length) {
      MiniModel m = miniModel({}, {});
      detail::Item item;
      item.id = std::string(length, 'i');
      item.name = "Lamp";
      item.description = "A lamp.";
      m.role.items.push_back(item);
      m.role.scenes[0].actions[0].give = {0};
      return m;
    };
    const std::size_t length = detail::kMaxSaveRecordBytes - worst(given(1)) + 1;
    REQUIRE(worst(given(length)) == detail::kMaxSaveRecordBytes);
    CHECK(problem(given(length)) == Problem::None);
    CHECK(problem(given(length + 1)) == Problem::TooLarge);
  }

  SUBCASE("a flag two actions set is in a record once") {
    const auto twice = [&push](std::size_t length) {
      MiniModel m = miniModel({std::string(length, 'a')}, {0});
      detail::Action again = push;
      again.set = {0};
      m.role.scenes[0].actions.push_back(again);
      return m;
    };
    const std::size_t length = detail::kMaxSaveRecordBytes - worst(twice(1)) + 1;
    REQUIRE(worst(twice(length)) == detail::kMaxSaveRecordBytes);
    CHECK(problem(twice(length)) == Problem::None);
    CHECK(problem(twice(length + 1)) == Problem::TooLarge);
  }

  SUBCASE("the longest scene id, not the start's") {
    const auto longer = [&push](std::size_t length) {
      MiniModel m = miniModel({std::string(length, 'a')}, {0});
      detail::Scene far;
      far.id = "hall_at_the_far_end_of_the_house";
      far.title = "Far hall";
      far.text = "Further on.";
      detail::Action back = push;
      back.label = "Go back";
      back.gotoScene = 0;
      far.actions.push_back(back);
      m.role.scenes.push_back(far);
      return m;
    };
    const std::size_t length = detail::kMaxSaveRecordBytes - worst(longer(1)) + 1;
    REQUIRE(worst(longer(length)) == detail::kMaxSaveRecordBytes);
    CHECK(problem(longer(length)) == Problem::None);
    CHECK(problem(longer(length + 1)) == Problem::TooLarge);
  }
}

TEST_CASE("packages: two flags can't share a name") {
  std::string b = packageWithFlags({"bell", "door"}, {});
  REQUIRE(adoptProblem(b) == Problem::None);
  put32(b, flagEntry(b, 1), le32(b, flagEntry(b, 0)));
  put32(b, flagEntry(b, 1) + 4, le32(b, flagEntry(b, 0) + 4));
  recrc(b);
  CHECK(adoptProblem(b) == Problem::BadGlobal);
}

TEST_CASE("packages: a table names at most as many entries as a compiled role has values") {
  // Every scene, item and flag is named by a TOML value at least once.
  std::vector<std::string> flags;
  for (std::size_t i = 0; i <= detail::kMaxCompiledRoleValues; ++i) {
    flags.push_back("f" + std::to_string(i));
  }
  detail::pkg::Limits roomy;
  roomy.maxFileBytes = 1u << 20;
  const std::string over = packageWithFlags(flags, {});
  flags.pop_back();
  CHECK(adoptProblem(packageWithFlags(flags, {}), roomy) == Problem::None);
  CHECK(adoptProblem(over, roomy) == Problem::BadGlobal);
}

TEST_CASE("packages: each scene starts where the one before ends, and the last ends the file") {
  MemoryStorage content = miniContent();
  const std::string good = compiledFrom(content.files, "mini/solo.tpk");
  REQUIRE_FALSE(good.empty());
  // Scene 1 indexed at scene 0's bytes: chunks that overlap would let a
  // small package make the CRCs read it many times over.
  std::string b = good;
  put32(b, le32(good, 20) + 36 + 20 + 8, static_cast<std::uint32_t>(chunkAt(good, 0)));
  recrc(b);
  CHECK(adoptProblem(b) == Problem::BadGlobal);
  // Four bytes after the last scene, counted in the header's file size.
  b = good + std::string(4, '\0');
  put32(b, 16, static_cast<std::uint32_t>(b.size()));
  recrc(b);
  CHECK(adoptProblem(b) == Problem::BadGlobal);
}

TEST_CASE("packages: shared string refs can't make a small package show megabytes of text") {
  // The writer deduplicates: 1,000 details with one 20 KB text make a small
  // package that would lay out 20 MB of lines.
  detail::Adventure adventure;
  adventure.id = "mini";
  detail::RoleInfo info;
  info.id = "solo";
  info.start = "hall";
  detail::RoleContent role;
  detail::Scene scene;
  scene.id = "hall";
  scene.title = "Hall";
  scene.text = "A hall.";
  std::string big;
  while (big.size() < 20000) {
    big += "word ";
  }
  big.pop_back();
  for (int i = 0; i < 1000; ++i) {
    detail::Detail d;
    d.text = big;
    scene.details.push_back(d);
  }
  scene.ending = true;
  role.scenes.push_back(scene);
  const std::string package = host::writePackage(adventure, info, role);
  REQUIRE(package.size() < detail::kMaxPackageBytes);
  CHECK(adoptProblem(package) == Problem::TooLarge);
  std::string error;
  CHECK_FALSE(host::checkPackage(package, adventure, info, role, "mini/solo.toml", error));
  CHECK(error.find("a scene's text over 32768 bytes") != std::string::npos);
}

// ---- the reader ---------------------------------------------------------------

TEST_CASE("packages: the reader names what is wrong with a package, and keeps nothing it refuses") {
  MemoryStorage content = miniContent();
  const std::string good = compiledFrom(content.files, "mini/solo.tpk");
  REQUIRE_FALSE(good.empty());
  REQUIRE(adoptProblem(good) == Problem::None);

  CHECK(adoptProblem(good.substr(0, 40)) == Problem::Truncated);
  CHECK(adoptProblem(good.substr(0, good.size() - 1)) == Problem::Truncated);
  CHECK(adoptProblem(good + "x") == Problem::BadHeader);
  {
    std::string b = good;
    b[0] = 'X';
    CHECK(adoptProblem(b) == Problem::BadMagic);
  }
  {
    std::string b = good;
    put16(b, 10, detail::pkg::kReaderVersion + 1);  // the oldest reader is newer than this one
    CHECK(adoptProblem(b) == Problem::NewerFormat);
  }
  {
    std::string b = good;
    put16(b, 8, 1);
    CHECK(adoptProblem(b) == Problem::OlderFormat);
  }
  {
    std::string b = good;
    put16(b, 12, detail::kSupportedFormat + 1);
    recrc(b);
    CHECK(adoptProblem(b) == Problem::NewerFormat);
  }
  {
    std::string b = good;
    b[61] = static_cast<char>(b[61] ^ 1);  // the header's CRC
    CHECK(adoptProblem(b) == Problem::BadHeader);
  }
  {
    std::string b = good;
    const std::size_t g = le32(b, 20);
    b[g + 40] = static_cast<char>(b[g + 40] ^ 1);  // inside the global section
    CHECK(adoptProblem(b) == Problem::BadGlobal);
  }
  {
    std::string b = good;
    const std::size_t c = chunkAt(b, 0);
    b[c + 70] = static_cast<char>(b[c + 70] ^ 1);  // inside the first scene
    CHECK(adoptProblem(b) == Problem::BadChunk);
  }
  {
    // A chunk from another compile of the package.
    std::string b = good;
    const std::size_t c = chunkAt(b, 1);
    b[c + 12] = static_cast<char>(b[c + 12] ^ 1);
    recrc(b);
    CHECK(adoptProblem(b) == Problem::Changed);
  }
  {
    // A record of a type this engine doesn't know: compiled for a newer one.
    std::string b = good;
    put32(b, chunkAt(b, 0) + 40, 1);
    recrc(b);
    CHECK(adoptProblem(b) == Problem::NewerFormat);
  }
  // Over the reader's limit, refused before anything is read.
  detail::pkg::Limits small;
  small.maxFileBytes = static_cast<std::uint32_t>(good.size() - 1);
  CHECK(adoptProblem(good, small) == Problem::TooLarge);

  detail::pkg::WholeImage image;
  Problem why = Problem::None;
  CHECK_FALSE(image.adopt(good.substr(0, good.size() - 1), detail::pkg::Limits{}, why));
  CHECK(image.residentBytes() == std::string().capacity());  // no allocation kept
}

TEST_CASE("packages: every flag, item and scene a scene names must be in range") {
  // The hall: two actions, one condition (!has:lamp), two effect indices
  // (give lamp, set door_open), the second action going to the next scene.
  MemoryStorage content = miniContent();
  const std::string good = compiledFrom(content.files, "mini/solo.tpk");
  REQUIRE_FALSE(good.empty());
  const std::size_t c = chunkAt(good, 0);
  REQUIRE(le32(good, c + 24) == 2);
  REQUIRE(le32(good, c + 28) == 1);
  REQUIRE(le32(good, c + 32) == 2);
  const std::size_t second = c + 68 + 64;
  const std::size_t condition = c + 68 + 2 * 64;
  const std::size_t effects = condition + 4;
  const std::size_t g = le32(good, 20);
  const std::uint32_t scenes = le32(good, g);
  const std::uint32_t items = le32(good, g + 4);
  const std::uint32_t flags = le32(good, g + 8);
  REQUIRE(good[condition] == 1);  // has:, an item
  struct Field {
    std::size_t at;
    std::uint32_t count;  // the first index out of range
  };
  // The condition's item, the first action's given item, the second's set
  // flag, the second's destination scene.
  for (const Field f : {Field{condition + 2, items}, Field{effects, items}, Field{effects + 2, flags},
                        Field{second + 56, scenes}}) {
    CAPTURE(f.at - c);
    std::string b = good;
    put16(b, f.at, static_cast<std::uint16_t>(f.count - 1));
    recrc(b);
    CHECK(adoptProblem(b) == Problem::None);  // the last index is in range
    for (std::uint32_t bad : {f.count, 999u}) {
      CAPTURE(bad);
      put16(b, f.at, static_cast<std::uint16_t>(bad));
      recrc(b);
      CHECK(adoptProblem(b) == Problem::BadChunk);
    }
  }
}

TEST_CASE("packages: a changed letter that leaves every structure valid is caught by the CRCs") {
  MemoryStorage content = miniContent();
  const std::string good = compiledFrom(content.files, "mini/solo.tpk");
  REQUIRE_FALSE(good.empty());
  const std::size_t g = le32(good, 20);
  const std::size_t description = good.find("Bright.");  // the lamp's, in the global section
  REQUIRE(description > g);
  REQUIRE(description < g + le32(good, 24));
  std::string b = good;
  b[description] = 'C';
  CHECK(adoptProblem(b) == Problem::BadGlobal);
  const std::size_t text = good.find("Fresh air.");  // a scene's text, in its chunk
  REQUIRE(text > g + le32(good, 24));
  b = good;
  b[text] = 'G';
  CHECK(adoptProblem(b) == Problem::BadChunk);
}

TEST_CASE("packages: the header's largest chunk must be the largest chunk indexed") {
  // A reader that sizes a buffer by the claim (a later bounded-residency
  // source) must never reserve memory no chunk needs.
  MemoryStorage content = miniContent();
  const std::string good = compiledFrom(content.files, "mini/solo.tpk");
  REQUIRE_FALSE(good.empty());
  for (std::int64_t delta : {1, 4096, -1}) {
    CAPTURE(delta);
    std::string b = good;
    put32(b, 36, static_cast<std::uint32_t>(static_cast<std::int64_t>(le32(b, 36)) + delta));
    recrc(b);
    CHECK(adoptProblem(b) != Problem::None);
  }
}

TEST_CASE("packages: actions can't share one span of a table, so nothing can copy it once each") {
  // The hall's second action names the first action's condition as its
  // own: the table's spans no longer add up to it.
  MemoryStorage content = miniContent();
  const std::string good = compiledFrom(content.files, "mini/solo.tpk");
  REQUIRE_FALSE(good.empty());
  std::string b = good;
  const std::size_t c = chunkAt(b, 0);
  REQUIRE(le32(b, c + 24) == 2);  // two actions, no details
  REQUIRE(le32(b, c + 20) == 0);
  const std::size_t second = c + 68 + 64;
  put16(b, second + 32, 0);  // conditions: first 0
  put16(b, second + 34, 1);  // count 1, the first action's
  recrc(b);
  CHECK(adoptProblem(b) == Problem::BadChunk);
}

TEST_CASE("packages: no single changed bit makes the reader read outside the package") {
  // Every bit of a small package flipped in turn, every CRC made right
  // again: the structural checks alone decide, and whatever they accept
  // reads only inside the package (the sanitizer builds check the reads).
  MemoryStorage content = miniContent();
  const std::string good = compiledFrom(content.files, "mini/solo.tpk");
  REQUIRE_FALSE(good.empty());
  int accepted = 0;
  for (std::size_t at = 0; at < good.size(); ++at) {
    for (int bit = 0; bit < 8; ++bit) {
      std::string b = good;
      b[at] = static_cast<char>(b[at] ^ (1 << bit));
      if (at >= 64 || at < 8) {
        recrc(b);  // past the header's fields the CRCs would catch every flip
      }
      detail::pkg::WholeImage image;
      Problem why = Problem::None;
      if (image.adopt(b, detail::pkg::Limits{}, why)) {
        ++accepted;
        CHECK(touchAll(image) > 0);
      } else {
        CHECK(why != Problem::None);
      }
    }
  }
  // Some flips stay valid (a letter of a text): the test reads them all.
  CHECK(accepted > 0);
}

// ---- Game -----------------------------------------------------------------------

TEST_CASE("packages: a missing package is an error naming it; once it's on the card, Enter plays") {
  if (readsPackages()) {
    return;  // with the hook the test doubles compile every package
  }
  MemoryStorage source = miniContent();
  std::map<std::string, std::string> card{{"mini/adventure.toml", kMiniAdventure}};
  FilesView content(card);
  MemoryStorage saves;
  Game g(content, saves, compiled("mini", "solo"));
  CHECK(g.snapshot().screen == "error");
  CHECK(g.snapshot().error == "mini/solo.tpk: the package is missing");
  CHECK(saves.writes == 0);
  card["mini/solo.tpk"] = compiledFrom(source.files, "mini/solo.tpk");
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
}

TEST_CASE("packages: a package compiled for another role or adventure is refused as such") {
  if (readsPackages()) {
    return;
  }
  // Two roles in one adventure: the second role's package put where the
  // first's belongs would play the wrong role under the first's saves.
  const std::string adventure = std::string(kMiniAdventure) +
                                "\n[[roles]]\nid = \"duo\"\nname = \"Duo\"\ndescription = \"Plays too.\"\n"
                                "start = \"hall\"\nfile = \"duo.toml\"\n";
  MemoryStorage source = miniContent(adventure);
  source.files["mini/duo.toml"] = kMiniRole;
  std::map<std::string, std::string> card{{"mini/adventure.toml", adventure},
                                          {"mini/solo.tpk", compiledFrom(source.files, "mini/duo.tpk")}};
  FilesView content(card);
  MemoryStorage saves;
  Game g(content, saves, compiled("mini", "solo"));
  CHECK(g.snapshot().screen == "error");
  CHECK(g.snapshot().error == "mini/solo.tpk: the package is for another adventure or role: compile it again");
  // Another adventure's package with the same role id.
  MemoryStorage other = miniContent(replaced(kMiniAdventure, "id = \"mini\"", "id = \"other\""));
  card["mini/solo.tpk"] = compiledFrom(other.files, "mini/solo.tpk");
  press(g, Key::Enter);
  CHECK(g.snapshot().error == "mini/solo.tpk: the package is for another adventure or role: compile it again");
  CHECK(saves.writes == 0);
  // adventure.toml now starts the role elsewhere: a package compiled
  // before that change would start it in the old place.
  card["mini/solo.tpk"] = compiledFrom(source.files, "mini/solo.tpk");
  card["mini/adventure.toml"] = replaced(adventure, "start = \"hall\"", "start = \"out\"");
  press(g, Key::Enter);
  CHECK(g.snapshot().error == "mini/solo.tpk: the package is for another adventure or role: compile it again");
  card["mini/adventure.toml"] = adventure;
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
}

TEST_CASE("packages: a package damaged on the card stops the role with its progress kept; the fixed one resumes") {
  if (readsPackages()) {
    return;
  }
  MemoryStorage source = miniContent();
  const std::string good = compiledFrom(source.files, "mini/solo.tpk");
  std::map<std::string, std::string> card{{"mini/adventure.toml", kMiniAdventure}, {"mini/solo.tpk", good}};
  FilesView content(card);
  MemoryStorage saves;
  Game g(content, saves, compiled("mini", "solo"));
  REQUIRE(chooseAction(g, "Take the lamp"));
  g.tick(1000000);
  REQUIRE(g.snapshot().items == std::vector<std::string>{"lamp"});
  const std::map<std::string, std::string> saved = saves.files;
  const int writes = saves.writes;
  card["mini/solo.tpk"][100] = static_cast<char>(card["mini/solo.tpk"][100] ^ 1);
  g.reloadContent();
  CHECK(g.snapshot().screen == "error");
  CHECK(g.snapshot().error == "mini/solo.tpk: the package index is damaged");
  press(g, Key::Enter);  // still damaged
  CHECK(g.snapshot().screen == "error");
  CHECK(saves.files == saved);
  CHECK(saves.writes == writes);
  card["mini/solo.tpk"] = good;
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});
}

TEST_CASE("packages: a package too large to read, or a failed read, is named; the role resumes once it reads") {
  if (readsPackages()) {
    return;
  }
  MemoryStorage source = miniContent();
  const std::string good = compiledFrom(source.files, "mini/solo.tpk");
  MemoryStorage card;
  card.files = {{"mini/adventure.toml", kMiniAdventure}, {"mini/solo.tpk", good}};
  FaultyStorage content(card);
  bool failing = false;
  content.readFilter = [&](const std::string& path, const ReadResult& r) {
    return failing && path == "mini/solo.tpk" ? statusRead(ReadResult::Status::Failed) : r;
  };
  MemoryStorage saves;
  Game g(content, saves, compiled("mini", "solo"));
  REQUIRE(chooseAction(g, "Take the lamp"));
  g.tick(1000000);
  const std::map<std::string, std::string> saved = saves.files;
  const int writes = saves.writes;
  // One byte over the device's limit: not read at all.
  card.files["mini/solo.tpk"] = std::string(detail::kMaxPackageBytes + 1, 'x');
  g.reloadContent();
  CHECK(g.snapshot().screen == "error");
  CHECK(g.snapshot().error == "mini/solo.tpk: the package is larger than this engine allows");
  CHECK(card.lastMaxBytes == detail::kMaxPackageBytes);
  card.files["mini/solo.tpk"] = good;
  failing = true;
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "error");
  CHECK(g.snapshot().error == "mini/solo.tpk: the package can't be read");
  CHECK(saves.files == saved);
  CHECK(saves.writes == writes);
  failing = false;
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});
}

TEST_CASE("packages: a card with adventure.toml and packages alone plays, in the library too") {
  if (readsPackages()) {
    return;
  }
  // What the compiler stages for the device: no role TOML at all.
  detail::Adventure adventure;
  MemoryStorage source = referenceContent("example", adventure);
  std::map<std::string, std::string> card{{"example/adventure.toml", source.files["example/adventure.toml"]}};
  for (const detail::RoleInfo& r : adventure.roles) {
    const std::string tpk = "example/" + detail::packageFileFor(r.file);
    card[tpk] = compiledFrom(source.files, tpk);
    REQUIRE_FALSE(card[tpk].empty());
  }
  MemoryStorage memory;
  memory.files = card;
  MemoryStorage saves;
  Game::Options options{"", "", true};
  options.compiledRoles = true;
  Game g(memory, saves, options);
  REQUIRE(g.snapshot().screen == "library");
  type(g, "1");
  REQUIRE(g.snapshot().screen == "title");
  type(g, "1");
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().roleId == adventure.roles[0].id);
  for (const std::string& path : memory.readPaths) {
    CAPTURE(path);
    const bool toml = path.size() >= 5 && path.compare(path.size() - 5, 5, ".toml") == 0;
    CHECK((!toml || path == "example/adventure.toml"));  // the role was read from its package only
  }
}

namespace {

struct Step {
  std::string label, answer;
  bool hasAnswer = false;
};

// Every save file after each step of a walkthrough, played by key presses
// through Game reading the TOML or the package.
std::vector<std::map<std::string, std::string>> savesAlong(MemoryStorage& content, const char* dir,
                                                           const std::string& roleId, bool packages,
                                                           const std::vector<Step>& steps, GameSnapshot& end) {
  MemoryStorage saves;
  Game::Options options{dir, roleId};
  options.compiledRoles = packages;
  Game g(content, saves, options);
  REQUIRE(g.snapshot().screen == "scene");
  std::vector<std::map<std::string, std::string>> out;
  for (const Step& step : steps) {
    CAPTURE(step.label);
    REQUIRE(chooseAction(g, step.label));
    if (step.hasAnswer) {
      answerPrompt(g, step.answer);
    }
    out.push_back(saves.files);
  }
  g.tick(1000000);
  for (int guard = 0; guard < 10 && g.snapshot().screen == "message"; ++guard) {
    press(g, Key::Enter);
    g.tick(1000000);
  }
  end = g.snapshot();
  return out;
}

}  // namespace

TEST_CASE("packages: TOML and the package write the same save bytes along every walkthrough, and resume each other's") {
  // Saves are by name (ADR-0004): a package's indices never reach a record,
  // so the bytes are the same whichever the role was read from, and a
  // rollback between the TOML and the compiled firmware keeps the progress.
  host::HostStorage disk(TANDEM_CONTENT_DIR);
  for (const auto& r : kReferenceRoles) {
    CAPTURE(r.dir);
    CAPTURE(r.role);
    detail::Adventure adventure;
    MemoryStorage content = referenceContent(r.dir, adventure);
    detail::WalkthroughSpec spec;
    std::string error;
    REQUIRE(detail::loadWalkthrough(disk, r.dir, r.role, spec, error) == detail::WalkthroughLoad::Loaded);
    std::vector<Step> steps;
    for (const detail::WalkthroughStep& s : spec.steps) {
      if (!s.hidden) {
        steps.push_back(Step{detail::normalizeLine(s.label), s.answer, s.hasAnswer});
      }
    }
    GameSnapshot tomlEnd;
    GameSnapshot packageEnd;
    const auto toml = savesAlong(content, r.dir, r.role, false, steps, tomlEnd);
    const auto package = savesAlong(content, r.dir, r.role, true, steps, packageEnd);
    REQUIRE(toml.size() == steps.size());
    REQUIRE_FALSE(toml.back().empty());
    CHECK(package == toml);
    CHECK(packageEnd.screen == "ending");
    CHECK(packageEnd.sceneId == spec.endScene);
    CHECK(packageEnd.sceneId == tomlEnd.sceneId);
    CHECK(packageEnd.flags == tomlEnd.flags);
    CHECK(packageEnd.items == tomlEnd.items);
    // Each sampled step's saves resume the same way from either source,
    // writing nothing.
    for (std::size_t k = 0; k < toml.size(); k += 5) {
      CAPTURE(k);
      MemoryStorage a;
      a.files = toml[k];
      MemoryStorage b;
      b.files = toml[k];
      Game fromToml(content, a, Game::Options{r.dir, r.role});
      Game fromPackage(content, b, compiled(r.dir, r.role));
      CHECK(fromPackage.snapshot().sceneId == fromToml.snapshot().sceneId);
      CHECK(fromPackage.snapshot().flags == fromToml.snapshot().flags);
      CHECK(fromPackage.snapshot().items == fromToml.snapshot().items);
      CHECK(fromPackage.snapshot().screen == fromToml.snapshot().screen);
      CHECK(fromPackage.screenText() == fromToml.screenText());
      CHECK(a.writes == 0);
      CHECK(b.writes == 0);
    }
  }
}

TEST_CASE("packages: the authoring storage compiles from the TOML first and never plays a stale package") {
  MemoryStorage inner = miniContent();
  inner.files["mini/solo.tpk"] = "an old package on the medium";
  host::CompilingStorage storage(inner);
  ReadResult r = storage.read("mini/solo.tpk", detail::kMaxPackageBytes);
  REQUIRE(r.ok());
  CHECK(r.data == compiledFrom(inner.files, "mini/solo.tpk"));
  CHECK(storage.compilations() == 1);
  r = storage.read("mini/solo.tpk", detail::kMaxPackageBytes);
  CHECK(storage.compilations() == 1);  // unchanged sources: kept
  // An edit compiles again; a TOML that doesn't compile fails, with the
  // compiler's message, rather than falling back to the old package.
  inner.files["mini/solo.toml"] = replaced(kMiniRole, "A hall.", "A long hall.");
  r = storage.read("mini/solo.tpk", detail::kMaxPackageBytes);
  REQUIRE(r.ok());
  CHECK(storage.compilations() == 2);
  inner.files["mini/solo.toml"] = "[scenes";
  r = storage.read("mini/solo.tpk", detail::kMaxPackageBytes);
  CHECK(r.status == ReadResult::Status::Failed);
  CHECK(storage.lastError().rfind("mini/solo.toml, line 1: not valid TOML", 0) == 0);
  inner.files["mini/solo.toml"] = kMiniRole;
  REQUIRE(storage.read("mini/solo.tpk", detail::kMaxPackageBytes).ok());
  CHECK(storage.lastError().empty());  // fixed: the old message is gone
  inner.files["mini/solo.toml"] = "[scenes";
  CHECK(storage.read("mini/solo.tpk", detail::kMaxPackageBytes).status == ReadResult::Status::Failed);
  // With no TOML beside it, a package on the medium is read as it is.
  inner.files.erase("mini/solo.toml");
  r = storage.read("mini/solo.tpk", detail::kMaxPackageBytes);
  REQUIRE(r.ok());
  CHECK(r.data == "an old package on the medium");
}

TEST_CASE("packages: the authoring storage compiles again when only adventure.toml changes") {
  MemoryStorage inner = miniContent();
  host::CompilingStorage storage(inner);
  REQUIRE(storage.read("mini/solo.tpk", detail::kMaxPackageBytes).ok());
  // The start scene is in the package (the identity check), so a package
  // kept from before this edit would be refused by the device.
  inner.files["mini/adventure.toml"] = replaced(kMiniAdventure, "start = \"hall\"", "start = \"out\"");
  const ReadResult r = storage.read("mini/solo.tpk", detail::kMaxPackageBytes);
  REQUIRE(r.ok());
  CHECK(storage.compilations() == 2);
  CHECK(r.data == compiledFrom(inner.files, "mini/solo.tpk"));
}

TEST_CASE("packages: a source the authoring storage can't read is named, and no package is played") {
  MemoryStorage backing = miniContent();
  backing.files["mini/solo.tpk"] = "an old package on the medium";
  FaultyStorage inner(backing);
  std::string failing = "mini/adventure.toml";
  inner.readFilter = [&](const std::string& path, const ReadResult& r) {
    return path == failing ? statusRead(ReadResult::Status::Failed) : r;
  };
  host::CompilingStorage storage(inner);
  CHECK(storage.read("mini/solo.tpk", detail::kMaxPackageBytes).status == ReadResult::Status::Failed);
  CHECK(storage.lastError() == "mini/adventure.toml: the file can't be read");
  failing = "mini/solo.toml";
  CHECK(storage.read("mini/solo.tpk", detail::kMaxPackageBytes).status == ReadResult::Status::Failed);
  CHECK(storage.lastError() == "mini/solo.toml: the file can't be read");
}

TEST_CASE("packages: a role's package is found through adventure.toml, whatever its file is called") {
  // The device stages "story" as story.tpk (packageFileFor), not story.toml's
  // ".tpk" twin: the authoring loop finds the role the same way.
  const std::string adventure = replaced(kMiniAdventure, "file = \"solo.toml\"", "file = \"story\"");
  std::map<std::string, std::string> files{{"mini/adventure.toml", adventure}, {"mini/story", kMiniRole}};
  MemoryStorage inner;
  inner.files = files;
  host::CompilingStorage storage(inner);
  const ReadResult r = storage.read("mini/story.tpk", detail::kMaxPackageBytes);
  REQUIRE(r.ok());
  CHECK(r.data == compiledFrom(files, "mini/story.tpk"));
  CHECK(storage.read("mini/story.toml", 1 << 16).status == ReadResult::Status::Missing);
  // And plays.
  MemoryStorage saves;
  Game g(storage, saves, compiled("mini", "solo"));
  CHECK(g.snapshot().screen == "scene");
}

TEST_CASE("packages: two roles that would be staged as one package are refused, naming both") {
  // FAT doesn't tell names apart by case, and "duo" and "duo.toml" both
  // stage as duo.tpk: each role would find the other's package.
  for (const char* file : {"SOLO.toml", "solo"}) {
    CAPTURE(file);
    const std::string adventure = std::string(kMiniAdventure) +
                                  "\n[[roles]]\nid = \"duo\"\nname = \"Duo\"\ndescription = \"Plays too.\"\n"
                                  "start = \"hall\"\nfile = \"" +
                                  file + "\"\n";
    MemoryStorage source = miniContent(adventure);
    source.files[std::string("mini/") + file] = kMiniRole;
    std::string toml;
    std::vector<host::CompiledRole> roles;
    std::string error;
    CHECK_FALSE(host::compileAdventure(source, "mini", toml, roles, error));
    CHECK(error == "mini/adventure.toml: the roles 'solo' and 'duo' would both be staged as " +
                       detail::packageFileFor(file) +
                       " (the card doesn't tell names apart by case); give each role its own file name");
    CHECK(roles.empty());
    std::string package;
    CHECK_FALSE(host::compilePackageAt(source, "mini/solo.tpk", package, error));
    CHECK(error.find("would both be staged as") != std::string::npos);
  }
}

TEST_CASE("packages: what a compile records as its sources is what it compiled, read once") {
  // A source changed while the compile runs must not be recorded as what
  // was compiled: the provenance's SHA-256s would describe other bytes.
  MemoryStorage backing = miniContent();
  FaultyStorage inner(backing);
  int roleReads = 0;
  inner.readFilter = [&](const std::string& path, const ReadResult& r) {
    if (path == "mini/solo.toml" && ++roleReads > 1) {
      return okRead(replaced(kMiniRole, "A hall.", "A long hall."));
    }
    return r;
  };
  std::string toml;
  std::vector<host::CompiledRole> roles;
  std::string error;
  REQUIRE(host::compileAdventure(inner, "mini", toml, roles, error));
  REQUIRE(roles.size() == 1);
  CHECK(roleReads == 1);
  CHECK(roles[0].source == kMiniRole);
  CHECK(roles[0].package == compiledFrom(backing.files, "mini/solo.tpk"));
}

// ---- the comparison and the provenance --------------------------------------

TEST_CASE("packages: every reference walkthrough plays the same from the TOML and from the fresh package") {
  if (readsPackages()) {
    return;  // with the hook the TOML Game would read packages too
  }
  host::HostStorage disk(TANDEM_CONTENT_DIR);
  host::CompilingStorage packages(disk);
  for (const auto& r : kReferenceRoles) {
    CAPTURE(r.dir);
    CAPTURE(r.role);
    const host::SourceComparison c = host::compareSources(disk, packages, r.dir, r.role);
    CAPTURE(c.message);
    CHECK(c.passed);
    CHECK(c.savesCompared > 0);
    CHECK(c.resumesCompared > 0);
  }
}

TEST_CASE("packages: the comparison catches a package that plays differently from its TOML") {
  if (readsPackages()) {
    return;  // with the hook the TOML Game would read the same changed package
  }
  detail::Adventure adventure;
  MemoryStorage content = referenceContent("example", adventure);
  host::HostStorage disk(TANDEM_CONTENT_DIR);
  content.files["example/walkthrough.toml"] = disk.read("example/walkthrough.toml", 1 << 20).data;
  const detail::RoleInfo& info = adventure.roles[0];
  const std::string toml = "example/" + info.file;
  const std::string tpk = "example/" + detail::packageFileFor(info.file);

  // Its words changed: the screens differ.
  detail::RoleContent role;
  std::string error;
  REQUIRE(detail::loadRole(content, adventure, info, role, error));
  MemoryStorage wordy = content;
  wordy.files[toml] = replaced(content.files[toml], role.scenes[role.start].title, "Somewhere else");
  REQUIRE(wordy.files[toml] != content.files[toml]);
  MemoryStorage staged;
  staged.files["example/adventure.toml"] = content.files["example/adventure.toml"];
  staged.files[tpk] = compiledFrom(wordy.files, tpk);
  REQUIRE_FALSE(staged.files[tpk].empty());
  host::SourceComparison c = host::compareSources(content, staged, "example", info.id);
  CHECK_FALSE(c.passed);
  CHECK(c.message.find("the screen text differs") != std::string::npos);

  // The same package as its own TOML: the comparison passes.
  staged.files[tpk] = compiledFrom(content.files, tpk);
  c = host::compareSources(content, staged, "example", info.id);
  CAPTURE(c.message);
  CHECK(c.passed);

  // No walkthrough for the role: skipped, not failed.
  content.files.erase("example/walkthrough.toml");
  c = host::compareSources(content, staged, "example", info.id);
  CHECK(c.skipped);
  CHECK_FALSE(c.passed);
}

TEST_CASE("packages: a role over the TOML path's limits is compared against the rules, its package alone") {
  if (readsPackages()) {
    return;
  }
  // Over the TOML path's 24 KB, within the compiler's limits: the device
  // plays only its package, and the TOML Game can't open it.
  const std::string role = std::string(kMiniRole) + "\n# " + std::string(detail::kMaxRoleFileBytes, 'c') + "\n";
  MemoryStorage content = miniContent(kMiniAdventure, role);
  content.files["mini/walkthrough.toml"] =
      "[roles.solo]\nsteps = [\n  { choose = \"Take the lamp\" },\n"
      "  { choose = \"Open the door\", answer = \"shut\", wrong = true },\n"
      "  { choose = \"Open the door\", answer = \"open\" },\n]\n"
      "end_scene = \"out\"\nflags = [\"door_open\"]\nitems = [\"lamp\"]\n";
  host::CompilingStorage fresh(content);
  host::SourceComparison c = host::compareSources(content, fresh, "mini", "solo");
  CAPTURE(c.message);
  CHECK(c.passed);
  CHECK(c.packageOnly);
  CHECK(c.stepsRun == 3);
  CHECK(c.resumesCompared == 1);
  // A package that gives nothing: the rules say the lamp is carried.
  MemoryStorage changed = content;
  changed.files["mini/solo.toml"] = replaced(role, "give = [\"lamp\"]", "");
  MemoryStorage staged;
  staged.files["mini/adventure.toml"] = kMiniAdventure;
  staged.files["mini/solo.tpk"] = compiledFrom(changed.files, "mini/solo.tpk");
  REQUIRE_FALSE(staged.files["mini/solo.tpk"].empty());
  c = host::compareSources(content, staged, "mini", "solo");
  CHECK_FALSE(c.passed);
  CHECK(c.message == "step 1 (\"Take the lamp\"): the package's items aren't the rules'");
  // A role within them is compared with its TOML Game as before.
  MemoryStorage small = miniContent();
  small.files["mini/walkthrough.toml"] = content.files["mini/walkthrough.toml"];
  host::CompilingStorage smallFresh(small);
  c = host::compareSources(small, smallFresh, "mini", "solo");
  CHECK(c.passed);
  CHECK_FALSE(c.packageOnly);
}

TEST_CASE("packages: SHA-256 gives the standard's digests") {
  CHECK(host::sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(host::sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(host::sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  CHECK(host::sha256Hex("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopq"
                        "rsmnopqrstnopqrstu") ==
        "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
  CHECK(host::sha256Hex(std::string(1000000, 'a')) ==
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

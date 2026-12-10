// Discovering the adventures in the content storage (docs/architecture.md,
// "Adventure library"): the order, unplayable and duplicate entries, and
// that only each adventure.toml is read.

#include <doctest.h>

#include <string>
#include <vector>

#include "content.hpp"
#include "library.hpp"
#include "support.hpp"

using namespace tandem;
using namespace tandem::detail;
using namespace tandem::test;

namespace {

std::vector<std::string> dirsOf(const Library& lib) {
  std::vector<std::string> out;
  for (const LibraryEntry& e : lib.entries) {
    out.push_back(e.dir);
  }
  return out;
}

const LibraryEntry& entry(const Library& lib, const std::string& dir) {
  const int i = lib.find(dir);
  REQUIRE(i >= 0);
  return lib.entries[static_cast<std::size_t>(i)];
}

}  // namespace

TEST_CASE("adventures are listed by directory name, whatever order the medium gives") {
  MemoryStorage s;
  addAdventure(s, "zebra", "zebra", "Zebra Crossing");
  addAdventure(s, "apple", "apple", "Apple Orchard");
  addAdventure(s, "Mango", "mango", "Mango Grove");  // byte order: capitals first
  addAdventure(s, "lighthouse", "lighthouse", "The Lighthouse");
  const Library lib = scanLibrary(s);
  REQUIRE(lib.status == Library::Status::Ok);
  CHECK(dirsOf(lib) == std::vector<std::string>{"Mango", "apple", "lighthouse", "zebra"});
  CHECK(entry(lib, "apple").playable());
  CHECK(entry(lib, "apple").id == "apple");
  CHECK(entry(lib, "apple").title == "Apple Orchard");
  CHECK(entry(lib, "apple").label == "Apple Orchard");
}

TEST_CASE("hidden directories are skipped; one without a loadable adventure.toml is listed, unplayable") {
  MemoryStorage s;
  addAdventure(s, "good", "good", "Good");
  s.files[".Trashes/x/adventure.toml"] = "whatever";
  s.emptyDirs = {".fseventsd", "empty"};
  s.files["broken/adventure.toml"] = "format = 1\nid = [";
  s.files["noformat/adventure.toml"] = "id = \"noformat\"\n";
  s.files["assets/picture.txt"] = "no adventure.toml here";
  const Library lib = scanLibrary(s);
  REQUIRE(lib.status == Library::Status::Ok);
  CHECK(dirsOf(lib) == std::vector<std::string>{"assets", "broken", "empty", "good", "noformat"});
  for (const char* dir : {"assets", "broken", "empty", "noformat"}) {
    CAPTURE(std::string(dir));
    const LibraryEntry& e = entry(lib, dir);
    CHECK(e.state == LibraryEntry::State::Broken);
    CHECK(e.id.empty());
    CHECK(e.label == std::string(dir) + " (can't be loaded)");
  }
  CHECK(entry(lib, "good").playable());
}

TEST_CASE("every directory with a duplicated id is unplayable, so no two share saves") {
  MemoryStorage s;
  addAdventure(s, "example", "example", "The Two Keys");
  addAdventure(s, "example-copy", "example", "The Two Keys (copy)");
  addAdventure(s, "z-third", "example", "Third");
  addAdventure(s, "other", "other", "Other");
  const Library lib = scanLibrary(s);
  REQUIRE(lib.status == Library::Status::Ok);
  for (const char* dir : {"example", "example-copy", "z-third"}) {
    CAPTURE(std::string(dir));
    CHECK(entry(lib, dir).state == LibraryEntry::State::DuplicateId);
    CHECK_FALSE(entry(lib, dir).playable());
  }
  CHECK(entry(lib, "example").sameIdAs == "example-copy");
  CHECK(entry(lib, "example-copy").sameIdAs == "example");
  CHECK(entry(lib, "z-third").sameIdAs == "example");
  CHECK(entry(lib, "example").label == "The Two Keys (same id as example-copy)");
  CHECK(entry(lib, "other").playable());

  // otherWithId: another directory with that id, never the one asked about.
  REQUIRE(lib.otherWithId("example", "example") != nullptr);
  CHECK(lib.otherWithId("example", "example")->dir == "example-copy");
  CHECK(lib.otherWithId("other", "other") == nullptr);
  CHECK(lib.otherWithId("other", "example") != nullptr);
  CHECK(lib.otherWithId("nobody", "example") == nullptr);
}

TEST_CASE("an id can't be a reserved name: the firmware's _diag folder or a hidden one") {
  MemoryStorage s;
  for (const char* id : {"_diag", ".hidden", "Upper"}) {
    s.files[std::string("dir_") + (id[0] == '_' ? "u" : id[0] == '.' ? "h" : "c") + "/adventure.toml"] =
        replaced(kMiniAdventure, "id = \"mini\"", std::string("id = \"") + id + "\"");
  }
  const Library lib = scanLibrary(s);
  REQUIRE(lib.entries.size() == 3);
  for (const LibraryEntry& e : lib.entries) {
    CAPTURE(e.dir);
    CHECK(e.state == LibraryEntry::State::Broken);
  }
}

TEST_CASE("scanning reads only each adventure.toml, once, under its size limit") {
  MemoryStorage s = exampleContent();
  addAdventure(s, "second", "second", "Second");
  s.files["broken/adventure.toml"] = "id = [";
  s.emptyDirs = {".hidden"};
  s.readPaths.clear();
  const Library lib = scanLibrary(s);
  REQUIRE(lib.entries.size() == 3);
  CHECK(s.readPaths ==
        std::vector<std::string>{"broken/adventure.toml", "example/adventure.toml", "second/adventure.toml"});
  CHECK(s.lastMaxBytes == kMaxAdventureFileBytes);
  CHECK(s.lists == 1);
  // What is kept is small: three short strings and a label per entry.
  for (const LibraryEntry& e : lib.entries) {
    CHECK(e.title.size() <= kMaxTitleChars);
  }
}

TEST_CASE("an empty, missing, crowded or unreadable content folder") {
  SUBCASE("nothing but hidden folders") {
    MemoryStorage s;
    s.emptyDirs = {".Spotlight-V100"};
    CHECK(scanLibrary(s).status == Library::Status::Empty);
  }
  SUBCASE("missing") {
    MemoryStorage s;
    s.listStatus = ListResult::Status::Missing;
    CHECK(scanLibrary(s).status == Library::Status::Missing);
  }
  SUBCASE("more folders than the library shows") {
    MemoryStorage s;
    for (std::size_t i = 0; i <= kMaxLibraryEntries; ++i) {
      addAdventure(s, "a" + std::to_string(100 + i), "a" + std::to_string(100 + i), "A");
    }
    const Library lib = scanLibrary(s);
    CHECK(lib.status == Library::Status::TooMany);
    CHECK(lib.entries.empty());
    CHECK(s.reads == 0);  // nothing read, so no arbitrary subset
    s.files.erase("a100/adventure.toml");
    s.files.erase("a100/solo.toml");
    CHECK(scanLibrary(s).entries.size() == kMaxLibraryEntries);
  }
  SUBCASE("can't be listed (a backend without listing)") {
    MemoryStorage s;
    s.listStatus = ListResult::Status::Failed;
    CHECK(scanLibrary(s).status == Library::Status::Unreadable);
  }
}

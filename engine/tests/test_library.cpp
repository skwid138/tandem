// Discovering the adventures in the content storage (docs/architecture.md,
// "Adventure library"): the order, unplayable and duplicate entries, and
// that only each adventure.toml is read.

#include <doctest.h>

#include <functional>
#include <string>
#include <vector>

#include "content.hpp"
#include "draw.hpp"
#include "layout.hpp"
#include "library.hpp"
#include "support.hpp"
#include "tandem/cue.hpp"
#include "tandem/game.hpp"

using namespace tandem;
using namespace tandem::detail;
using namespace tandem::test;

namespace {

const Game::Options kLibrary{"", "", true};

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
    // A named string, not a temporary: GCC 15's -Wdangling-reference can't
    // tell that the returned reference points into lib.
    const std::string name(dir);
    const LibraryEntry& e = entry(lib, name);
    CHECK(e.state == LibraryEntry::State::Broken);
    // An id that parses is kept even though the file fails, so it still
    // counts in the duplicate check (noformat's); the others have none.
    CHECK(e.id == (name == "noformat" ? "noformat" : ""));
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

TEST_CASE("an adventure or role id over 32 characters is an error: saves are kept under them") {
  const std::string id32 = "a" + std::string(31, 'b');
  const std::string id33 = id32 + "c";
  MemoryStorage s;
  addAdventure(s, "ok", id32, "Fits");
  addAdventure(s, "long", id33, "Too Long");
  s.files["longrole/adventure.toml"] = replaced(kMiniAdventure, "id = \"solo\"", "id = \"" + id33 + "\"");
  s.files["longrole/solo.toml"] = kMiniRole;
  const Library lib = scanLibrary(s);
  REQUIRE(lib.status == Library::Status::Ok);
  const std::string ok = "ok";
  const std::string longDir = "long";
  const std::string longRole = "longrole";
  CHECK(entry(lib, ok).playable());
  CHECK(entry(lib, longDir).state == LibraryEntry::State::Broken);
  CHECK(entry(lib, longDir).id.empty());  // too long to reserve: it can never play anyway
  CHECK(entry(lib, longRole).state == LibraryEntry::State::Broken);

  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  type(g, "1");  // long
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error == "long/adventure.toml, line 2: 'id' is 33 characters long; at most 32, because the "
                              "saves are kept under it");
  press(g, Key::Escape);
  type(g, "2");
  type(g, "2");  // longrole
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error.find("longrole/adventure.toml, line 7: role 1: 'id' is 33 characters long; at most 32") ==
        0);
}

TEST_CASE("what the library keeps is bounded: 16 entries, short ids and titles, directory names as the medium allows") {
  MemoryStorage s;
  for (int i = 0; i < 16; ++i) {
    // The longest of everything: a 255-byte directory name (the FAT and
    // POSIX limit), a 32-character id, a 38-character title.
    const std::string dir = std::to_string(10 + i) + std::string(253, 'd');
    addAdventure(s, dir, "a" + std::to_string(10 + i) + std::string(29, 'x'), std::string(38, 'T'));
  }
  const Library lib = scanLibrary(s);
  REQUIRE(lib.status == Library::Status::Ok);
  REQUIRE(lib.entries.size() == 16);
  std::size_t bytes = 0;
  for (const LibraryEntry& e : lib.entries) {
    bytes += e.dir.size() + e.id.size() + e.title.size() + e.label.size() + e.sameIdAs.size();
  }
  CHECK(bytes < 16 * 1024);  // docs/architecture.md, "RAM"
}

TEST_CASE("a twin whose adventure.toml parses but fails validation still reserves its id") {
  MemoryStorage s;
  addAdventure(s, "a", "same", "A");
  addAdventure(s, "b", "same", "B");
  // b's title is one character too long: b can't play, but its id is known.
  s.files["b/adventure.toml"] = replaced(s.files["b/adventure.toml"], "title = \"B\"", "title = \"" + std::string(39, 'B') + "\"");
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  CHECK(bodyRow(g, 1) == "1. A (same id as b)");
  CHECK(bodyRow(g, 2) == "2. b (can't be loaded)");
  type(g, "1");
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error.find("a/adventure.toml: the id 'same' is also used by b/adventure.toml.") == 0);
  CHECK(saves.readPaths.empty());
}

TEST_CASE("the duplicate check reads the card again when an adventure is chosen, not the list on screen") {
  MemoryStorage s;
  addAdventure(s, "a", "foo", "Original");
  addAdventure(s, "b", "bar", "Other");
  MemoryStorage saves;
  {
    Game g(s, saves, kLibrary);
    type(g, "1");
    type(g, "1");
    REQUIRE(chooseAction(g, "Take the lamp"));  // foo/slot0/solo.sav
  }
  Game g(s, saves, kLibrary);  // the list on screen: a is foo, b is bar
  // While it is shown, the original is copied to z-old, which keeps the id.
  s.files["z-old/adventure.toml"] = s.files["a/adventure.toml"];
  s.files["z-old/solo.toml"] = s.files["a/solo.toml"];
  type(g, "1");
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error.find("a/adventure.toml: the id 'foo' is also used by z-old/adventure.toml.") == 0);
}

TEST_CASE("if the card can't be scanned when an adventure is chosen, nothing plays") {
  MemoryStorage s = exampleContent();
  addAdventure(s, "mini", "mini", "Mini");
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  REQUIRE(g.snapshot().screen == "library");
  s.listStatus = ListResult::Status::Failed;  // the duplicate check has nothing to go on
  type(g, "1");
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error == "The content folder can't be listed.");
  CHECK(saves.readPaths.empty());
  s.listStatus = ListResult::Status::Ok;
  press(g, Key::Enter);  // a retry scans again, and plays
  CHECK(g.snapshot().screen == "title");
}

TEST_CASE("hidden directories don't count toward the 16, up to a headroom of 8") {
  MemoryStorage s;
  for (int i = 0; i < 16; ++i) {
    addAdventure(s, "adv" + std::to_string(10 + i), "adv" + std::to_string(10 + i), "A");
  }
  s.emptyDirs = {".Trashes", ".fseventsd", ".Spotlight-V100"};
  Library lib = scanLibrary(s);
  CHECK(lib.status == Library::Status::Ok);
  CHECK(lib.entries.size() == 16);
  for (int i = 0; i < 6; ++i) {
    s.emptyDirs.insert(".hidden" + std::to_string(i));
  }
  CHECK(scanLibrary(s).status == Library::Status::TooMany);  // 16 + 9 hidden: past the headroom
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

// ---- the library screen through the Game facade ------------------------------

namespace {


bool shows(const Game& g, const std::string& text) { return flatText(g).find(text) != std::string::npos; }

// The example (two roles) and the mini adventure, side by side.
MemoryStorage twoAdventures() {
  MemoryStorage s = exampleContent();
  addAdventure(s, "mini", "mini", "Mini");
  return s;
}

// Past any message, Esc on the scene or ending, then the menu entry with
// this text.
void menuPick(Game& g, const std::string& entry) {
  g.tick(1000000);
  for (int guard = 0; guard < 10 && g.snapshot().screen == "message"; ++guard) {
    press(g, Key::Enter);
    g.tick(1000000);
  }
  press(g, Key::Escape);
  REQUIRE(g.snapshot().screen == "menu");
  const int n = menuNumber(g, entry);
  REQUIRE(n > 0);
  g.handleKey(characterKey(static_cast<char>('0' + n)));
}

}  // namespace

TEST_CASE("the library lists the titles by directory, numbered; unplayable ones say why") {
  MemoryStorage s;
  addAdventure(s, "b-second", "second", "Second Story");
  addAdventure(s, "a-first", "first", "First Story");
  s.files["c-broken/adventure.toml"] = "id = [";
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  CHECK(g.snapshot().screen == "library");
  CHECK(g.snapshot().adventureDir.empty());
  CHECK(g.screenText().rfind("Adventures\nChoose an adventure:\n1. First Story\n2. Second Story\n"
                             "3. c-broken (can't be loaded)\n",
                             0) == 0);
  CHECK(g.screenText().find("1-9 or ;/. and Enter: choose") != std::string::npos);
  press(g, Key::Escape);  // the top: nowhere to go back to
  type(g, "i4");
  CHECK(g.snapshot().screen == "library");
  CHECK(saves.reads == 0);
  CHECK(saves.writes == 0);
}

TEST_CASE("choosing an adventure opens its role selection; Escape there goes back to the library") {
  MemoryStorage s = twoAdventures();
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  type(g, "1");
  CHECK(g.snapshot().screen == "title");
  CHECK(g.snapshot().adventureDir == "example");
  CHECK(g.screenText().rfind("The Two Keys\nChoose your role:", 0) == 0);
  CHECK(g.screenText().find("1-9/Enter: choose a role  Esc: back") != std::string::npos);
  press(g, Key::Escape);
  CHECK(g.snapshot().screen == "library");
  press(g, Key::Down);
  press(g, Key::Enter);
  CHECK(g.snapshot().adventureDir == "mini");
  type(g, "1");
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
}

TEST_CASE("each adventure and role keeps its own saves, and going back to the library keeps them") {
  MemoryStorage s = twoAdventures();
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  type(g, "2");  // mini
  type(g, "1");  // solo
  REQUIRE(chooseAction(g, "Take the lamp"));
  menuPick(g, "Choose another adventure");
  CHECK(g.snapshot().screen == "library");
  CHECK(g.snapshot().roleId.empty());
  CHECK(bodyRow(g, 2) == "2. Mini");  // the one just left is still selected
  type(g, "1");  // the example
  type(g, "1");  // the archivist
  REQUIRE(chooseAction(g, "Walk to the stacks"));
  menuPick(g, "Choose another role");
  type(g, "2");  // the gardener: its own slots, a fresh start
  CHECK(g.snapshot().sceneId == "potting_shed");
  CHECK(g.snapshot().items.empty());
  menuPick(g, "Choose another adventure");
  type(g, "2");
  type(g, "1");
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});  // resumed
  menuPick(g, "Choose another adventure");
  type(g, "1");
  type(g, "1");
  CHECK(g.snapshot().sceneId == "stacks");  // resumed
  std::vector<std::string> files;
  for (const auto& f : saves.files) {
    files.push_back(f.first);
  }
  CHECK(files == std::vector<std::string>{"example/slot0/archivist.sav", "mini/slot0/solo.sav"});
}

TEST_CASE("an unplayable entry shows its error; Enter retries; the menu leads back to the library") {
  MemoryStorage s = twoAdventures();
  s.files["broken/adventure.toml"] = "id = [";
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  REQUIRE(bodyRow(g, 1) == "1. broken (can't be loaded)");
  type(g, "1");
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().adventureDir == "broken");
  CHECK(g.snapshot().error.find("broken/adventure.toml, line 1:") == 0);
  CHECK(g.screenText().find("Enter: try again  Esc: menu  ;/.") != std::string::npos);
  press(g, Key::Enter);
  CHECK(shows(g, "Still failing after 1 retry."));
  press(g, Key::Escape);
  CHECK(g.screenText().rfind("Menu\n1. Back\n2. Choose another adventure\n\n", 0) == 0);
  type(g, "1");  // Back: to the error
  CHECK(g.snapshot().screen == "error");
  press(g, Key::Escape);
  type(g, "2");
  CHECK(g.snapshot().screen == "library");
  CHECK(bodyRow(g, 1) == "1. broken (can't be loaded)");
  // Fixed on the card: choosing it reads it again, and the next visit to
  // the library lists it by its title.
  addAdventure(s, "broken", "fixed", "Fixed Now");
  type(g, "1");
  CHECK(g.snapshot().screen == "title");
  press(g, Key::Escape);
  CHECK(bodyRow(g, 1) == "1. Fixed Now");
  CHECK(saves.writes == 0);
}

TEST_CASE("a duplicated id can't be played, whether chosen or reached by a reload; saves stay apart") {
  MemoryStorage s;
  addAdventure(s, "a", "same", "A");
  addAdventure(s, "b", "same", "B");
  addAdventure(s, "c", "own", "C");
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  CHECK(bodyRow(g, 1) == "1. A (same id as b)");
  CHECK(bodyRow(g, 2) == "2. B (same id as a)");
  type(g, "1");
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error ==
        "a/adventure.toml: the id 'same' is also used by b/adventure.toml. Each adventure needs its own id, because "
        "its saves are kept under it.");
  CHECK(saves.readPaths.empty());  // no slot was even read
  press(g, Key::Escape);
  type(g, "2");  // Choose another adventure
  type(g, "3");
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));  // own/slot0/solo.sav
  const auto before = saves.files;
  // C's id is changed on the card to B's while it is being played.
  s.files["c/adventure.toml"] = replaced(s.files["c/adventure.toml"], "id = \"own\"", "id = \"same\"");
  g.reloadContent();
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error.find("c/adventure.toml: the id 'same' is also used by a/adventure.toml.") == 0);
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "error");
  CHECK(saves.files == before);
  s.files["c/adventure.toml"] = replaced(s.files["c/adventure.toml"], "id = \"same\"", "id = \"own\"");
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});
}

TEST_CASE("no adventures, a missing, crowded or unreadable folder: an error, and Enter lists again") {
  struct Case {
    const char* name;
    std::function<void(MemoryStorage&)> breakIt;
    const char* error;
  };
  const Case cases[] = {
      {"empty", [](MemoryStorage& s) { s.files.clear(); },
       "No adventures: the content folder holds no adventure folders."},
      {"missing", [](MemoryStorage& s) { s.listStatus = ListResult::Status::Missing; },
       "The content folder is missing."},
      {"crowded",
       [](MemoryStorage& s) {
         for (int i = 0; i < 20; ++i) {
           s.emptyDirs.insert("extra" + std::to_string(i));
         }
       },
       "The content folder holds more than 16 folders: remove some, then try again."},
      {"unreadable", [](MemoryStorage& s) { s.listStatus = ListResult::Status::Failed; },
       "The content folder can't be listed."},
  };
  for (const Case& c : cases) {
    const std::string name = c.name;
    CAPTURE(name);
    MemoryStorage good = twoAdventures();
    MemoryStorage s = good;
    c.breakIt(s);
    MemoryStorage saves;
    Game g(s, saves, kLibrary);
    REQUIRE(g.snapshot().screen == "error");
    CHECK(g.snapshot().error == c.error);
    press(g, Key::Enter);
    CHECK(g.snapshot().screen == "error");
    CHECK(shows(g, "Still failing after 1 retry."));
    s = good;
    press(g, Key::Enter);
    CHECK(g.snapshot().screen == "library");
  }
}

TEST_CASE("leaving with progress that isn't saved tries once more, then asks before leaving without it") {
  MemoryStorage s = twoAdventures();
  MemoryStorage card;
  RemovableStorage saves(card);
  Game g(s, saves, kLibrary);
  type(g, "2");
  type(g, "1");
  saves.pull();
  REQUIRE(chooseAction(g, "Take the lamp"));  // the save fails: in memory only
  menuPick(g, "Choose another adventure");
  CHECK(g.snapshot().screen == "menu");
  CHECK(shows(g, "Your latest progress isn't saved: the saves can't be written right now. Leave without it? It "
                 "will be lost."));
  CHECK(g.screenText().find("Enter: leave anyway  Esc: stay") != std::string::npos);
  press(g, Key::Escape);  // stay
  CHECK(g.snapshot().screen == "menu");
  press(g, Key::Escape);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});

  saves.insert();  // back in, stale until the next attempt refreshes it
  menuPick(g, "Choose another adventure");
  CHECK(g.snapshot().screen == "library");
  type(g, "2");
  type(g, "1");
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});  // it was saved on the way out

  // Out again; this time the player leaves without the unsaved ending.
  saves.pull();
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  REQUIRE(g.snapshot().screen == "ending");
  menuPick(g, "Choose another adventure");
  REQUIRE(shows(g, "Leave without it?"));
  press(g, Key::Enter);  // leave anyway
  CHECK(g.snapshot().screen == "library");
  saves.insert();
  type(g, "2");
  type(g, "1");  // the card was put back: the role remounts it to read
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");  // the ending wasn't saved
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});
}

TEST_CASE("Choose another role asks before leaving progress that isn't saved, too") {
  MemoryStorage s = exampleContent();
  MemoryStorage card;
  RemovableStorage saves(card);
  Game g(s, saves, Game::Options{"example", ""});
  type(g, "1");
  saves.pull();
  REQUIRE(chooseAction(g, "Walk to the stacks"));  // fails
  menuPick(g, "Choose another role");
  CHECK(g.snapshot().screen == "menu");
  CHECK(shows(g, "Leave without it?"));
  press(g, Key::Escape);
  press(g, Key::Escape);
  CHECK(g.snapshot().sceneId == "stacks");
  saves.insert();
  menuPick(g, "Choose another role");
  CHECK(g.snapshot().screen == "title");
  type(g, "1");
  CHECK(g.snapshot().sceneId == "stacks");
}

TEST_CASE("a card that never takes a save can't trap the player: leave anyway, in either mode") {
  for (const bool library : {false, true}) {
    CAPTURE(library);
    MemoryStorage s = twoAdventures();
    MemoryStorage card;
    FaultyStorage saves(card);
    saves.failAllWrites = true;  // read-only, full or failing
    Game g(s, saves, library ? kLibrary : Game::Options{"example", ""});
    if (library) {
      type(g, "1");
    }
    type(g, "1");
    REQUIRE(chooseAction(g, "Walk to the stacks"));
    const std::string leave = library ? "Choose another adventure" : "Choose another role";
    menuPick(g, leave);
    REQUIRE(shows(g, "Leave without it?"));
    press(g, Key::Enter);
    CHECK(g.snapshot().screen == (library ? "library" : "title"));
  }
}

TEST_CASE("progress too large to save is blamed on the adventure, not the card") {
  if (readsPackages()) {
    // The compiler refuses a role whose worst-case save can't fit
    // (test_packages.cpp), so compiled content can't reach this state.
    return;
  }
  std::string flags;
  for (int i = 0; i < 150; ++i) {
    flags += std::string(flags.empty() ? "" : ", ") + "\"flag_with_a_rather_long_name_" + std::to_string(100 + i) + "\"";
  }
  const std::string role = replaced(kMiniRole, "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"",
                                    "[[scenes.hall.actions]]\nlabel = \"Note everything\"\nset = [" + flags +
                                        "]\n\n[[scenes.hall.actions]]\nlabel = \"Take the lamp\"");
  MemoryStorage s = miniContent(kMiniAdventure, role);
  addAdventure(s, "other", "other", "Other");
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  type(g, "1");
  type(g, "1");
  REQUIRE(chooseAction(g, "Note everything"));  // the record would exceed the save limit
  menuPick(g, "Choose another adventure");
  CHECK(shows(g, "Your latest progress can't be saved: this adventure records more than a save can hold. Leave "
                 "without it? It will be lost."));
  CHECK_FALSE(shows(g, "card"));
  CHECK(saves.writes == 0);
}

TEST_CASE("leaving from the error screen saves the progress held in memory first, or asks") {
  MemoryStorage s = twoAdventures();
  MemoryStorage card;
  RemovableStorage saves(card);
  Game g(s, saves, kLibrary);
  type(g, "2");
  type(g, "1");
  saves.pull();
  REQUIRE(chooseAction(g, "Take the lamp"));  // fails: the lamp is in memory only
  const std::string role = s.files["mini/solo.toml"];
  s.files["mini/solo.toml"] = "[";
  g.reloadContent();  // the card is still out: the error says so, and the lamp is kept
  REQUIRE(g.snapshot().screen == "error");
  press(g, Key::Escape);
  REQUIRE(menuNumber(g, "Choose another adventure") > 0);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another adventure"))));
  CHECK(g.snapshot().screen == "menu");
  CHECK(shows(g, "Leave without it?"));
  press(g, Key::Escape);
  press(g, Key::Escape);
  REQUIRE(g.snapshot().screen == "error");  // stayed, with the lamp still held
  saves.insert();
  s.files["mini/solo.toml"] = role;
  press(g, Key::Enter);  // retry: remounted, loaded
  REQUIRE(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});

  // The card is fine now, the role file breaks again: leaving from the
  // error screen saves the lamp on the way out.
  s.files["mini/solo.toml"] = "[";
  g.reloadContent();
  REQUIRE(g.snapshot().screen == "error");
  const int writes = saves.writes;
  press(g, Key::Escape);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another adventure"))));
  CHECK(g.snapshot().screen == "library");
  CHECK(saves.writes == writes + 1);
  s.files["mini/solo.toml"] = role;
  type(g, "2");
  type(g, "1");
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});
}

TEST_CASE("progress held in memory for one adventure never reaches another") {
  MemoryStorage s;
  addAdventure(s, "mini", "mini", "Mini");
  addAdventure(s, "twin", "twin", "Twin");
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  type(g, "1");
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));
  const std::string role = s.files["mini/solo.toml"];
  s.files["mini/solo.toml"] = "[";
  g.reloadContent();  // fails: the lamp is held in memory
  REQUIRE(g.snapshot().screen == "error");
  press(g, Key::Escape);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another adventure"))));
  REQUIRE(g.snapshot().screen == "library");
  s.files["mini/solo.toml"] = role;
  const std::string twinRole = s.files["twin/solo.toml"];
  s.files["twin/solo.toml"] = "[";
  type(g, "2");
  type(g, "1");
  REQUIRE(g.snapshot().screen == "error");
  s.files["twin/solo.toml"] = twinRole;
  press(g, Key::Enter);  // twin loads: it never had a lamp
  REQUIRE(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());
}

TEST_CASE("progress left without saving doesn't come back when the same role is chosen again") {
  MemoryStorage s = twoAdventures();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(s, saves, kLibrary);
  type(g, "2");
  type(g, "1");
  saves.failAllWrites = true;
  REQUIRE(chooseAction(g, "Take the lamp"));  // not saved
  const std::string role = s.files["mini/solo.toml"];
  s.files["mini/solo.toml"] = "[";
  g.reloadContent();  // fails: the lamp is held in memory
  REQUIRE(g.snapshot().screen == "error");
  press(g, Key::Escape);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another adventure"))));
  REQUIRE(shows(g, "Leave without it?"));
  press(g, Key::Enter);  // leave without it
  REQUIRE(g.snapshot().screen == "library");
  type(g, "2");
  type(g, "1");  // the same role, its file still broken: its slots were closed when it was left
  REQUIRE(g.snapshot().screen == "error");
  s.files["mini/solo.toml"] = role;
  saves.failAllWrites = false;
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());  // left behind, as the player confirmed
}

TEST_CASE("a reset writes nothing from a duplicate's error or from the library screen (a fixed role)") {
  MemoryStorage s;
  addAdventure(s, "a", "same", "A");
  addAdventure(s, "b", "same", "B");
  addAdventure(s, "c", "own", "C");
  MemoryStorage saves;
  Game g(s, saves, Game::Options{"", "solo", true});
  type(g, "3");  // C, its fixed role: straight to its scene
  REQUIRE(g.snapshot().screen == "scene");
  menuPick(g, "Choose another adventure");
  REQUIRE(g.snapshot().screen == "library");
  const auto before = saves.files;
  CHECK_FALSE(g.resetProgress());  // F6 on the library screen: no adventure chosen
  CHECK(saves.files == before);
  CHECK(g.snapshot().screen == "library");  // and nothing else happens
  type(g, "1");  // A: its id is duplicated
  REQUIRE(g.snapshot().screen == "error");
  CHECK_FALSE(g.resetProgress());
  CHECK(saves.files == before);
}

TEST_CASE("a restart from another adventure's error writes that adventure's slots, never the last one's") {
  // The slots were last opened for mini's role; the restart must aim them
  // at the adventure on the error screen before writing.
  MemoryStorage s = twoAdventures();
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  type(g, "2");
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));  // mini/slot0/solo.sav
  const std::string mini = saves.files["mini/slot0/solo.sav"];
  menuPick(g, "Choose another adventure");
  s.files["example/archivist.toml"] = "[";
  type(g, "1");  // the example
  type(g, "1");  // the archivist: its role file is broken
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.resetProgress());
  CHECK(saves.files["mini/slot0/solo.sav"] == mini);
  CHECK(saves.files.count("mini/slot1/solo.sav") == 0);
  CHECK(saves.files.count("example/slot0/archivist.sav") == 1);
}

TEST_CASE("the library's error screen remounts the card before listing again") {
  MemoryStorage backing;
  addAdventure(backing, "mini", "mini", "Mini");
  RemovableStorage card(backing);
  card.pull();
  MemoryStorage saves;
  Game g(card, saves, kLibrary);
  REQUIRE(g.snapshot().screen == "error");
  card.insert();  // back in, stale until refreshed
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "library");
}

TEST_CASE("a single adventure is unchanged: no library, no Choose another adventure") {
  MemoryStorage s = twoAdventures();
  MemoryStorage saves;
  Game g(s, saves, Game::Options{"mini", "solo"});
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().adventureDir == "mini");
  CHECK(s.lists == 0);
  press(g, Key::Escape);
  CHECK(g.screenText().rfind("Menu\n1. Continue\n2. Restart this role\n\n", 0) == 0);
  MemoryStorage broken = miniContent("format = 2\n");
  Game e(broken, saves, Game::Options{"mini", "solo"});
  press(e, Key::Escape);
  CHECK(e.snapshot().screen == "error");
}

TEST_CASE("a long library scrolls with the selection, and numbers pick the first nine") {
  MemoryStorage s;
  for (int i = 0; i < 14; ++i) {
    const std::string n = std::to_string(10 + i);
    addAdventure(s, "adv" + n, "adv" + n, "Adventure " + n);
  }
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  for (int i = 0; i < 13; ++i) {
    press(g, Key::Down);
  }
  CHECK(bodyRow(g, 10) == "14. Adventure 23");
  press(g, Key::Enter);
  CHECK(g.snapshot().adventureDir == "adv23");
  press(g, Key::Escape);
  CHECK(bodyRow(g, 10) == "14. Adventure 23");  // still selected and in view
  type(g, "9");
  CHECK(g.snapshot().adventureDir == "adv18");
}

TEST_CASE("ten or more entries widen the number column, so two-digit numbers keep their gap") {
  MemoryStorage s;
  for (int i = 0; i < 10; ++i) {
    addAdventure(s, "adv" + std::to_string(10 + i), "adv" + std::to_string(10 + i), "Adventure " + std::to_string(10 + i));
  }
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  CHECK(bodyRow(g, 1) == " 1. Adventure 10");
  CHECK(bodyRow(g, 10) == "10. Adventure 19");
  // Nine or fewer keep the narrow column.
  MemoryStorage few = twoAdventures();
  Game h(few, saves, kLibrary);
  CHECK(bodyRow(h, 1) == "1. The Two Keys");
}

TEST_CASE("a selected unplayable entry stays dimmed") {
  MemoryStorage s = twoAdventures();
  s.files["broken/adventure.toml"] = "id = [";
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  REQUIRE(bodyRow(g, 1) == "1. broken (can't be loaded)");
  Framebuffer frame;
  g.render(frame);
  const int top = detail::kBodyTop + detail::kLineHeight;  // row 1, selected
  int dim = 0;
  int bright = 0;
  for (int y = top; y < top + detail::kLineHeight; ++y) {
    for (int x = 0; x < detail::kScrollBarX - 1; ++x) {
      dim += frame.pixel(x, y) == detail::palette::kSelectedDim ? 1 : 0;
      bright += frame.pixel(x, y) == detail::palette::kSelectedText ? 1 : 0;
    }
  }
  CHECK(frame.pixel(1, top) == detail::palette::kSelectedBack);
  CHECK(dim > 20);
  CHECK(bright == 0);
  press(g, Key::Down);  // a playable entry, selected: bright as before
  g.render(frame);
  const int next = detail::kBodyTop + 2 * detail::kLineHeight;
  int nextBright = 0;
  for (int y = next; y < next + detail::kLineHeight; ++y) {
    for (int x = 0; x < detail::kScrollBarX - 1; ++x) {
      nextBright += frame.pixel(x, y) == detail::palette::kSelectedText ? 1 : 0;
    }
  }
  CHECK(nextBright > 20);
}

// ---- cues on the library's screens (tandem/cue.hpp) -------------------------

namespace {

std::string drainedCues(Game& g) {
  std::string out;
  Cue buffer[4];
  for (std::size_t n; (n = g.takeCues(buffer, 4)) > 0;) {
    for (std::size_t i = 0; i < n; ++i) {
      out += (out.empty() ? "" : " ") + std::string(cueName(buffer[i]));
    }
  }
  return out;
}

}  // namespace

TEST_CASE("library cues: Move in the list, Select to choose, Back to return, Problem for what can't be played") {
  MemoryStorage s = twoAdventures();
  s.files["broken/adventure.toml"] = "id = [";
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  CHECK(drainedCues(g) == "");  // starting is silent
  press(g, Key::Down);
  CHECK(drainedCues(g) == "move");
  press(g, Key::Up);
  CHECK(drainedCues(g) == "move");
  press(g, Key::Up);  // already at the top
  press(g, Key::Escape);  // the library is the top
  CHECK(drainedCues(g) == "");

  type(g, "1");  // broken: its error
  REQUIRE(g.snapshot().screen == "error");
  CHECK(drainedCues(g) == "problem");
  press(g, Key::Enter);  // a retry that fails again
  CHECK(drainedCues(g) == "problem");
  press(g, Key::Escape);  // the error's menu
  CHECK(drainedCues(g) == "back");
  type(g, "2");  // Choose another adventure
  REQUIRE(g.snapshot().screen == "library");
  CHECK(drainedCues(g) == "select");

  type(g, "2");  // the example: its role selection
  REQUIRE(g.snapshot().screen == "title");
  CHECK(drainedCues(g) == "select");
  press(g, Key::Escape);  // back to the library
  REQUIRE(g.snapshot().screen == "library");
  CHECK(drainedCues(g) == "back");
  type(g, "3");  // mini
  type(g, "1");  // its role
  REQUIRE(g.snapshot().screen == "scene");
  CHECK(drainedCues(g) == "select select");
  press(g, Key::Escape);
  CHECK(drainedCues(g) == "back");
  type(g, "4");  // Continue, Restart this role, Choose another role, Choose another adventure
  REQUIRE(g.snapshot().screen == "library");
  CHECK(drainedCues(g) == "select");
}

TEST_CASE("library cues: a duplicated id and a library that can't be listed are Problem") {
  MemoryStorage s;
  addAdventure(s, "a", "same", "A");
  addAdventure(s, "b", "same", "B");
  MemoryStorage saves;
  Game g(s, saves, kLibrary);
  type(g, "1");
  REQUIRE(g.snapshot().screen == "error");
  CHECK(drainedCues(g) == "problem");

  MemoryStorage none;
  none.listStatus = ListResult::Status::Failed;
  Game e(none, saves, kLibrary);
  REQUIRE(e.snapshot().screen == "error");
  CHECK(drainedCues(e) == "");  // starting is silent, even on an error
  press(e, Key::Enter);
  CHECK(drainedCues(e) == "problem");
  none = twoAdventures();
  press(e, Key::Enter);  // listed now
  REQUIRE(e.snapshot().screen == "library");
  CHECK(drainedCues(e) == "select");
}

TEST_CASE("library cues: leaving with progress that isn't saved asks first, like a restart") {
  MemoryStorage s = twoAdventures();
  MemoryStorage card;
  RemovableStorage saves(card);
  Game g(s, saves, kLibrary);
  type(g, "2");
  type(g, "1");
  saves.pull();
  REQUIRE(chooseAction(g, "Take the lamp"));
  g.tick(1000000);
  press(g, Key::Enter);  // past the message
  drainedCues(g);
  press(g, Key::Escape);
  type(g, "4");  // Choose another adventure: the save fails again, so it asks
  REQUIRE(g.snapshot().screen == "menu");
  CHECK(drainedCues(g) == "back select");
  press(g, Key::Enter);  // leave anyway
  REQUIRE(g.snapshot().screen == "library");
  CHECK(drainedCues(g) == "select");
}

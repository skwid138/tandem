// The engine allocates at load time and on saves, never per frame or per
// key (CLAUDE.md, architecture "Constraints"), and keeps nothing made for a
// role once the player has left it. This file replaces the global operator
// new of the test binary with a counting one; the other tests are
// unaffected.

#include <doctest.h>

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <map>
#include <new>
#include <string>
#include <vector>

#include "role_source.hpp"
#include "save.hpp"
#include "support.hpp"
#include "tandem/framebuffer.hpp"
#include "tandem/game.hpp"
#include "tandem/sound.hpp"

namespace {
std::atomic<long> gAllocations{0};
// What is allocated now, in blocks and bytes. Each block carries its size
// in a header, because the unsized delete doesn't say. The header keeps the
// alignment operator new must give (16 bytes on Apple arm64, where
// max_align_t is only 8); malloc gives at least that.
std::atomic<long> gLiveBlocks{0};
std::atomic<long> gLiveBytes{0};
constexpr std::size_t kHeader = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
static_assert(kHeader >= sizeof(std::size_t), "the header holds the block's size");

void* allocate(std::size_t size) noexcept {
  ++gAllocations;
  void* raw = std::malloc(kHeader + size);
  if (raw == nullptr) {
    return nullptr;
  }
  *static_cast<std::size_t*>(raw) = size;
  ++gLiveBlocks;
  gLiveBytes += static_cast<long>(size);
  return static_cast<unsigned char*>(raw) + kHeader;
}

void release(void* p) noexcept {
  if (p == nullptr) {
    return;
  }
  void* raw = static_cast<unsigned char*>(p) - kHeader;
  --gLiveBlocks;
  gLiveBytes -= static_cast<long>(*static_cast<std::size_t*>(raw));
  std::free(raw);
}
}  // namespace

void* operator new(std::size_t size) {
  if (void* p = allocate(size)) {
    return p;
  }
  throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return operator new(size); }
// The nothrow forms must be replaced too: the standard library takes some
// buffers from them (libstdc++'s and libc++'s stable_sort, for one). Left
// alone, they would come from the default allocator but be freed below,
// which ASan reports as a mismatch, and they would go uncounted.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void operator delete(void* p, const std::nothrow_t&) noexcept { release(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { release(p); }
void operator delete(void* p) noexcept { release(p); }
void operator delete[](void* p) noexcept { release(p); }
void operator delete(void* p, std::size_t) noexcept { release(p); }
void operator delete[](void* p, std::size_t) noexcept { release(p); }

using namespace tandem;
using namespace tandem::test;

namespace {
long allocationsDuring(void (*fn)(Game&, Framebuffer&), Game& g, Framebuffer& f) {
  const long before = gAllocations.load();
  fn(g, f);
  return gAllocations.load() - before;
}
}  // namespace

TEST_CASE("frames, ticks, navigation, typing and looking allocate nothing") {
  MemoryStorage content = exampleContent();
  MemoryStorage saves;
  Framebuffer frame;
  Game g(content, saves, Game::Options{"example", "archivist"});

  // The typewriter running, frame by frame.
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              for (int i = 0; i < 200; ++i) {
                game.tick(16);
                if (game.needsRender()) {
                  game.render(f);
                }
              }
            },
            g, frame) == 0);

  // Moving around the screens without changing the state.
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              press(game, Key::Down);
              press(game, Key::Up);
              game.handleKey(characterKey('.'));
              press(game, Key::Enter);  // the actions menu
              press(game, Key::Down);
              press(game, Key::Up);
              game.handleKey(characterKey('i'));  // inventory
              press(game, Key::Escape);
              press(game, Key::Escape);  // back to the scene
              game.render(f);
            },
            g, frame) == 0);

  // Typing at a prompt and a wrong answer.
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              press(game, Key::Enter);
              game.handleKey(characterKey('1'));  // "Try the cabinet dials"
              for (char c : {'1', '2', '3'}) {
                game.handleKey(characterKey(c));
                game.render(f);
              }
              press(game, Key::Backspace);
              game.handleKey(characterKey('9'));
              press(game, Key::Enter);  // wrong: a message
              game.tick(100000);
              game.render(f);
              press(game, Key::Enter);   // back to the prompt
              press(game, Key::Escape);  // back to the menu
            },
            g, frame) == 0);
}

TEST_CASE("a look action allocates nothing; a state change does (its save record)") {
  const std::string role = replaced(kMiniRole, "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"",
                                    "[[scenes.hall.actions]]\nlabel = \"Look\"\ntext = \"Dust.\"\n\n"
                                    "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"");
  MemoryStorage content = miniContent(kMiniAdventure, role);
  MemoryStorage saves;
  Framebuffer frame;
  Game g(content, saves, Game::Options{"mini", "solo"});
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              press(game, Key::Enter);
              game.handleKey(characterKey('1'));  // Look
              game.render(f);
              press(game, Key::Enter);  // back to the scene
              press(game, Key::Enter);  // and its actions
            },
            g, frame) == 0);
  // The positive control: the counter does see the engine allocate.
  CHECK(allocationsDuring([](Game& game, Framebuffer&) { game.handleKey(characterKey('2')); }, g, frame) > 0);
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});
}

TEST_CASE("queueing and draining cues allocates nothing") {
  MemoryStorage content = exampleContent();
  MemoryStorage saves;
  Framebuffer frame;
  Game g(content, saves, Game::Options{"example", "archivist"});
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer&) {
              Cue cues[4];
              for (int i = 0; i < 40; ++i) {
                game.tick(16);  // Reveal cues
                press(game, i % 2 == 0 ? Key::Down : Key::Up);
                while (game.takeCues(cues, 4) > 0) {
                }
              }
              // More than the ring holds, undrained: the overflow is dropped.
              for (int i = 0; i < 40; ++i) {
                press(game, i % 2 == 0 ? Key::Enter : Key::Escape);
              }
              while (game.takeCues(cues, 4) > 0) {
              }
            },
            g, frame) == 0);
}

TEST_CASE("rendering cue sounds allocates nothing") {
  const long before = gAllocations.load();
  {
    CueVoice voice;
    std::int16_t samples[256];
    for (std::size_t i = 0; i < kCueCount; ++i) {
      voice.start(static_cast<Cue>(i));
      for (int chunk = 0; chunk < 100; ++chunk) {
        voice.render(samples, 256);
      }
    }
    voice.setLevel(SoundLevel::Off);
    voice.render(samples, 256);
  }
  CHECK(gAllocations.load() - before == 0);
}

TEST_CASE("the library screen: frames and moving the selection allocate nothing") {
  MemoryStorage content;
  for (int i = 0; i < 12; ++i) {
    const std::string n = std::to_string(10 + i);
    addAdventure(content, "adv" + n, "adv" + n, "Adventure " + n);
  }
  MemoryStorage saves;
  Framebuffer frame;
  Game g(content, saves, Game::Options{"", "", true});
  REQUIRE(g.snapshot().screen == "library");
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              for (int i = 0; i < 11; ++i) {
                press(game, Key::Down);
                game.tick(16);
                game.render(f);
              }
              game.handleKey(characterKey(';'));
              press(game, Key::Escape);  // the top: nothing happens
              game.render(f);
            },
            g, frame) == 0);
}

// What outlives a role. On the device the heap is one block shared by
// everything: something made for a role, after its content loaded, that is
// still allocated once the player has left the role can sit in the middle of
// the memory the next role needs in one piece (issue #31).
namespace {

struct Live {
  long blocks;
  long bytes;
};

Live live() { return Live{gLiveBlocks.load(), gLiveBytes.load()}; }

// A card for counting what the engine keeps. Every file's name and bytes are
// reserved up front, so a read or a write allocates only what the engine
// takes (the bytes it reads, the names it lists) and frees again, as an SD
// card would. (MemoryStorage logs each read path, which a count would see.)
// Counts the role reads by kind, so a test can say which source served the
// role.
class CountingCard : public Storage {
 public:
  explicit CountingCard(const std::map<std::string, std::string>& files, std::size_t spare = 8) {
    files_.resize(files.size() + spare);
    std::size_t i = 0;
    for (const auto& f : files) {
      files_[i].used = true;
      files_[i].name = f.first;
      files_[i].data = f.second;
      ++i;
    }
    for (File& f : files_) {
      f.name.reserve(128);
      f.data.reserve(f.data.size() > detail::kMaxSaveRecordBytes ? f.data.size() : detail::kMaxSaveRecordBytes);
    }
  }

  ReadResult read(const std::string& path, std::size_t maxBytes) override {
    if (path == unreadable) {
      return statusRead(ReadResult::Status::Failed);
    }
    if (endsWith(path, ".tpk")) {
      ++packageReads;
    } else if (endsWith(path, ".toml") && !endsWith(path, "adventure.toml")) {
      ++roleTomlReads;
    }
    for (const File& f : files_) {
      if (f.used && f.name == path) {
        return f.data.size() > maxBytes ? statusRead(ReadResult::Status::TooLarge) : okRead(f.data);
      }
    }
    return statusRead(ReadResult::Status::Missing);
  }

  bool write(const std::string& path, const std::string& data) override {
    if (failWrites) {
      return false;
    }
    for (File& f : files_) {
      if (f.used && f.name == path) {
        f.data.assign(data);  // within its reserve: no allocation
        return true;
      }
    }
    for (File& f : files_) {
      if (!f.used) {
        f.used = true;
        f.name.assign(path);
        f.data.assign(data);
        return true;
      }
    }
    return false;  // full
  }

  // The first path components of the files at the root; only the root is
  // ever listed (the library).
  ListResult listDirectories(const std::string& path, std::size_t maxEntries) override {
    ListResult r;
    r.status = ListResult::Status::Ok;
    if (!path.empty()) {
      r.status = ListResult::Status::Missing;
      return r;
    }
    for (const File& f : files_) {
      const std::size_t slash = f.name.find('/');
      if (!f.used || slash == std::string::npos) {
        continue;
      }
      const std::string dir = f.name.substr(0, slash);
      bool seen = false;
      for (const std::string& n : r.names) {
        seen = seen || n == dir;
      }
      if (!seen) {
        r.names.push_back(dir);
      }
    }
    if (r.names.size() > maxEntries) {
      r.names.clear();
      r.status = ListResult::Status::TooMany;
    }
    return r;
  }

  bool failWrites = false;
  std::string unreadable;  // a file whose every read fails
  int packageReads = 0;
  int roleTomlReads = 0;

 private:
  struct File {
    bool used = false;
    std::string name;
    std::string data;
  };

  static bool endsWith(const std::string& s, const char* tail) {
    const std::string_view t(tail);
    return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0;
  }

  std::vector<File> files_;  // sized and reserved in the constructor, never grown
};

// Replaces every `from` in `text` with `to`, and says how many there were.
int replaceAll(std::string& text, const std::string& from, const std::string& to) {
  int count = 0;
  for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
    ++count;
  }
  return count;
}

// The example adventure, and in package mode each role's compiled package
// beside its TOML, as the host compiler stages them on a card. The
// archivist's id may be replaced: adventure.toml declares it, and the
// gardener's clues name it.
std::map<std::string, std::string> exampleCard(bool packages, const std::string& archivistId = "archivist") {
  std::map<std::string, std::string> files = exampleContent().files;
  if (archivistId != "archivist") {
    REQUIRE(replaceAll(files.at("example/adventure.toml"), "id = \"archivist\"", "id = \"" + archivistId + "\"") == 1);
    REQUIRE(replaceAll(files.at("example/gardener.toml"), "\"archivist:", "\"" + archivistId + ":") > 0);
  }
  if (packages) {
    MemoryStorage view;
    view.files = files;
    for (const char* stem : {"archivist", "gardener"}) {
      const std::string tpk = std::string("example/") + stem + ".tpk";
      std::string package;
      std::string error;
      REQUIRE_MESSAGE(host::compilePackageAt(view, tpk, package, error), error);
      files[tpk] = package;
    }
  }
  return files;
}

// Holds the suite's role source for one test: the suite also runs with every
// role read from its package (TANDEM_ROLE_SOURCE=package), which would
// otherwise turn the TOML half into a second package half.
class RoleSourceMode {
 public:
  explicit RoleSourceMode(bool packages) : before_(detail::compiledRolesForTests()) {
    detail::setCompiledRolesForTests(packages);
  }
  ~RoleSourceMode() { detail::setCompiledRolesForTests(before_); }
  RoleSourceMode(const RoleSourceMode&) = delete;
  RoleSourceMode& operator=(const RoleSourceMode&) = delete;

 private:
  bool before_;
};

// Escape to the in-game menu, then its entry by number.
void chooseMenuEntry(Game& g, const std::string& entry);

void pickFromMenu(Game& g, const std::string& entry) {
  g.tick(1000000);
  for (int guard = 0; guard < 10 && g.snapshot().screen == "message"; ++guard) {
    press(g, Key::Enter);
    g.tick(1000000);
  }
  press(g, Key::Escape);
  chooseMenuEntry(g, entry);
}

// Chooses an entry of the menu on screen.
void chooseMenuEntry(Game& g, const std::string& entry) {
  REQUIRE(g.snapshot().screen == "menu");
  const std::string text = g.screenText();
  const std::size_t at = text.find(". " + entry);
  REQUIRE(at != std::string::npos);
  REQUIRE(at > 0);
  g.handleKey(characterKey(text[at - 1]));
}

// The role's state after a play: the cabinet opened, the note taken.
void openTheCabinet(Game& g) {
  REQUIRE(chooseAction(g, "Try the cabinet dials"));
  answerPrompt(g, "4127");
  g.tick(1000000);
}

}  // namespace

TEST_CASE("leaving a role keeps nothing made for it, through either exit, in both role sources") {
  for (const bool packages : {false, true}) {
    for (const bool toAdventures : {false, true}) {
      CAPTURE(packages);
      CAPTURE(toAdventures);
      const RoleSourceMode mode(packages);
      CountingCard content(exampleCard(packages));
      CountingCard saves({});
      Game::Options options;
      options.library = true;
      options.compiledRoles = packages;
      Game g(content, saves, options);
      REQUIRE(g.snapshot().screen == "library");
      type(g, "1");  // the example adventure
      REQUIRE(g.snapshot().screen == "title");
      // The baseline: no role chosen yet, on the screen the exit leads to.
      // Choosing a role reads the adventure and the library again, into
      // fresh objects, so they count the same either way.
      const std::string exitEntry = toAdventures ? "Choose another adventure" : "Choose another role";
      const std::string exitScreen = toAdventures ? "library" : "title";
      if (toAdventures) {
        press(g, Key::Escape);  // back to the library, the adventure read once
        REQUIRE(g.snapshot().screen == "library");
      }
      const Live before = live();
      const auto chooseArchivist = [&] {
        if (toAdventures) {
          type(g, "1");
        }
        REQUIRE(g.snapshot().screen == "title");
        type(g, "1");  // the archivist
        REQUIRE(g.snapshot().roleId == "archivist");
      };

      // A fresh role, played and saved, then left.
      chooseArchivist();
      openTheCabinet(g);
      REQUIRE(g.snapshot().flags == std::vector<std::string>{"cabinet_open"});
      pickFromMenu(g, exitEntry);
      REQUIRE(g.snapshot().screen == exitScreen);
      CHECK(live().blocks == before.blocks);
      CHECK(live().bytes == before.bytes);

      // The same role resumed from its save, then left.
      chooseArchivist();
      REQUIRE(g.snapshot().flags == std::vector<std::string>{"cabinet_open"});
      REQUIRE(g.snapshot().items == std::vector<std::string>{"note"});
      pickFromMenu(g, exitEntry);
      REQUIRE(g.snapshot().screen == exitScreen);
      CHECK(live().blocks == before.blocks);
      CHECK(live().bytes == before.bytes);

      // Which source served the role.
      CHECK((content.packageReads > 0) == packages);
      CHECK((content.roleTomlReads > 0) == !packages);
    }
  }
}

TEST_CASE("leaving a role resumed with flags its content doesn't mention keeps none of them") {
  for (const bool packages : {false, true}) {
    CAPTURE(packages);
    const RoleSourceMode mode(packages);
    CountingCard content(exampleCard(packages));
    CountingCard saves({});
    // The archivist's save holds flags from content this one doesn't have
    // (ADR-0004 keeps them), long enough to be allocated by any standard
    // library.
    {
      detail::PortableState kept;
      kept.scene = "reading_room";
      kept.flags = {"a_flag_from_another_version_of_the_content", "cabinet_open",
                    "zz_another_flag_from_another_version_of_it"};
      kept.items = {"note"};
      const std::string record = detail::encodeSaveRecord(1000, "example", "archivist", kept);
      REQUIRE(saves.write(detail::slotPath("example", "archivist", 0), record));
    }
    Game::Options options;
    options.adventureDir = "example";
    options.compiledRoles = packages;
    Game g(content, saves, options);
    REQUIRE(g.snapshot().screen == "title");
    const Live before = live();

    type(g, "1");
    REQUIRE(g.snapshot().flags.size() == 3);  // the kept flags are part of the state
    pickFromMenu(g, "Choose another role");
    REQUIRE(g.snapshot().screen == "title");
    CHECK(live().blocks == before.blocks);
    CHECK(live().bytes == before.bytes);
    CHECK((content.packageReads > 0) == packages);
  }
}

TEST_CASE("the unsaved-progress question: staying keeps the role and its progress; leaving keeps nothing of it") {
  for (const bool packages : {false, true}) {
    for (const bool toAdventures : {false, true}) {
      CAPTURE(packages);
      CAPTURE(toAdventures);
      const RoleSourceMode mode(packages);
      CountingCard content(exampleCard(packages));
      CountingCard saves({});
      Game::Options options;
      options.library = true;
      options.compiledRoles = packages;
      Game g(content, saves, options);
      type(g, "1");  // the example adventure
      REQUIRE(g.snapshot().screen == "title");
      const std::string exitEntry = toAdventures ? "Choose another adventure" : "Choose another role";
      const std::string exitScreen = toAdventures ? "library" : "title";
      if (toAdventures) {
        press(g, Key::Escape);  // back to the library, the adventure read once
        REQUIRE(g.snapshot().screen == "library");
      }
      const Live before = live();

      if (toAdventures) {
        type(g, "1");
      }
      type(g, "1");  // the archivist
      saves.failWrites = true;  // a card that takes no save: the progress is in memory only
      openTheCabinet(g);
      REQUIRE(g.snapshot().flags == std::vector<std::string>{"cabinet_open"});

      pickFromMenu(g, exitEntry);
      REQUIRE(g.snapshot().screen == "menu");
      REQUIRE(flatText(g).find("Leave without it?") != std::string::npos);
      press(g, Key::Escape);  // stay
      press(g, Key::Escape);  // back to the scene
      REQUIRE(g.snapshot().screen == "scene");
      CHECK(g.snapshot().roleId == "archivist");
      CHECK(g.snapshot().flags == std::vector<std::string>{"cabinet_open"});
      CHECK(g.snapshot().items == std::vector<std::string>{"note"});

      pickFromMenu(g, exitEntry);
      REQUIRE(flatText(g).find("Leave without it?") != std::string::npos);
      press(g, Key::Enter);  // leave anyway
      REQUIRE(g.snapshot().screen == exitScreen);
      CHECK(live().blocks == before.blocks);
      CHECK(live().bytes == before.bytes);
      CHECK((content.packageReads > 0) == packages);
    }
  }
}

TEST_CASE("leaving a role with a long id keeps nothing of it, in both role sources") {
  // An id longer than any standard library keeps inside the string (15
  // bytes in libstdc++, 22 in libc++), within the 32 the content allows.
  const std::string longId = "archivist_of_the_long_quiet_hall";
  REQUIRE(longId.size() == 32);
  for (const bool packages : {false, true}) {
    CAPTURE(packages);
    const RoleSourceMode mode(packages);
    CountingCard content(exampleCard(packages, longId));
    CountingCard saves({});
    Game::Options options;
    options.adventureDir = "example";
    options.compiledRoles = packages;
    Game g(content, saves, options);
    REQUIRE(g.snapshot().screen == "title");
    const Live before = live();

    type(g, "1");
    REQUIRE(g.snapshot().roleId == longId);
    openTheCabinet(g);
    pickFromMenu(g, "Choose another role");
    REQUIRE(g.snapshot().screen == "title");
    CHECK(live().blocks == before.blocks);
    CHECK(live().bytes == before.bytes);
    CHECK((content.packageReads > 0) == packages);
  }
}

TEST_CASE("leaving from a saves error keeps nothing of the save the player was asked to play on from") {
  for (const bool packages : {false, true}) {
    CAPTURE(packages);
    const RoleSourceMode mode(packages);
    CountingCard content(exampleCard(packages));
    // The archivist's newest save is in slot 0; slot 1 can't be read.
    CountingCard saves({});
    {
      detail::PortableState progress;
      progress.scene = "reading_room";
      progress.flags = {"cabinet_open"};
      progress.items = {"note"};
      REQUIRE(saves.write(detail::slotPath("example", "archivist", 0),
                          detail::encodeSaveRecord(1, "example", "archivist", progress)));
    }
    saves.unreadable = detail::slotPath("example", "archivist", 1);
    Game::Options options;
    options.library = true;
    options.compiledRoles = packages;
    Game g(content, saves, options);
    REQUIRE(g.snapshot().screen == "library");

    // The archivist's saves error, left through the one way out it offers,
    // after asking (or not) to play on from the save that can be read. The
    // error's own text stays until the next error replaces it, so the two
    // are compared with each other.
    const auto leaveFromTheError = [&](bool asked) {
      type(g, "1");  // the example adventure
      type(g, "1");  // the archivist
      REQUIRE(g.snapshot().screen == "error");
      press(g, Key::Escape);
      if (asked) {
        chooseMenuEntry(g, "Use the save that can still be read");
        REQUIRE(flatText(g).find("Play on from the save that can still be read?") != std::string::npos);
        press(g, Key::Escape);  // not confirmed
      }
      chooseMenuEntry(g, "Choose another adventure");
      REQUIRE(g.snapshot().screen == "library");
      return live();
    };
    leaveFromTheError(false);  // once first, so the error's text is there both times
    const Live withoutAsking = leaveFromTheError(false);
    const Live afterAsking = leaveFromTheError(true);
    CHECK(afterAsking.blocks == withoutAsking.blocks);
    CHECK(afterAsking.bytes == withoutAsking.bytes);
    CHECK((content.packageReads > 0) == packages);
  }
}

TEST_CASE("leaving from an error with progress held only in memory keeps none of it") {
  for (const bool packages : {false, true}) {
    CAPTURE(packages);
    const RoleSourceMode mode(packages);
    CountingCard content(exampleCard(packages));
    CountingCard saves({});
    saves.failWrites = true;  // nothing is ever saved: each round starts fresh
    Game::Options options;
    options.library = true;
    options.compiledRoles = packages;
    Game g(content, saves, options);
    REQUIRE(g.snapshot().screen == "library");
    const std::string roleFile = packages ? "example/archivist.tpk" : "example/archivist.toml";
    const std::string role = content.read(roleFile, 1u << 20).data;

    // The archivist, played (or not) on a card that takes no save, then its
    // file broken and the content reloaded: the error screen holds what was
    // played in memory. Left through the error's way out. The error's own
    // text stays until the next error replaces it, so the two rounds are
    // compared with each other.
    const auto leaveFromTheError = [&](bool played) {
      type(g, "1");  // the example adventure
      type(g, "1");  // the archivist
      REQUIRE(g.snapshot().screen == "scene");
      if (played) {
        openTheCabinet(g);
        REQUIRE(g.snapshot().flags == std::vector<std::string>{"cabinet_open"});
      }
      REQUIRE(content.write(roleFile, "["));
      g.reloadContent();
      REQUIRE(g.snapshot().screen == "error");
      press(g, Key::Escape);
      chooseMenuEntry(g, "Choose another adventure");
      if (played) {
        REQUIRE(flatText(g).find("Leave without it?") != std::string::npos);
        press(g, Key::Enter);  // leave anyway
      }
      REQUIRE(g.snapshot().screen == "library");
      REQUIRE(content.write(roleFile, role));
      return live();
    };
    leaveFromTheError(false);  // once first, so the error's text is there both times
    const Live unplayed = leaveFromTheError(false);
    const Live played = leaveFromTheError(true);
    CHECK(played.blocks == unplayed.blocks);
    CHECK(played.bytes == unplayed.bytes);
    CHECK((content.packageReads > 0) == packages);
  }
}

TEST_CASE("closing the save slots frees everything they keep of the role") {
  // Ids at the 32-character limit, longer than any standard library keeps
  // inside the string (15 bytes in libstdc++, 22 in libc++), like the
  // slots' paths.
  const std::string adventureId = "an_adventure_with_a_long_id_here";
  const std::string roleId = "a_role_with_an_id_just_as_long_x";
  REQUIRE(adventureId.size() == 32);
  REQUIRE(roleId.size() == 32);
  CountingCard saves({});
  detail::PortableState progress;
  progress.scene = "a_scene_with_a_long_id_like_them";
  progress.flags = {"a_flag_with_a_long_name_like_them"};
  progress.items = {"an_item_with_a_long_name_as_well"};
  REQUIRE(saves.write(detail::slotPath(adventureId, roleId, 0),
                      detail::encodeSaveRecord(1, adventureId, roleId, progress)));
  saves.unreadable = detail::slotPath(adventureId, roleId, 1);
  detail::SaveSlots slots(saves);
  const Live before = live();

  // One slot can't be read: the slots keep the other's record for the
  // player to agree to, and the path of the one that can't.
  {
    detail::PortableState out;
    REQUIRE(slots.open(adventureId, roleId, out) == detail::SaveSlots::Found::Unavailable);
    REQUIRE(slots.hasReadableRecord());
    REQUIRE(slots.unreadablePath() == saves.unreadable);
  }
  slots.close();
  CHECK_FALSE(slots.isFor(adventureId, roleId));
  CHECK(live().blocks == before.blocks);
  CHECK(live().bytes == before.bytes);

  // Both read: the slots keep the newest record, and a save replaces it.
  saves.unreadable.clear();
  {
    detail::PortableState out;
    REQUIRE(slots.open(adventureId, roleId, out) == detail::SaveSlots::Found::Record);
    REQUIRE(slots.save(out));
  }
  slots.close();
  CHECK_FALSE(slots.isFor(adventureId, roleId));
  CHECK(live().blocks == before.blocks);
  CHECK(live().bytes == before.bytes);

  // Closed slots open again as before any open().
  {
    detail::PortableState out;
    CHECK(slots.open(adventureId, roleId, out) == detail::SaveSlots::Found::Record);
    CHECK(out.scene == progress.scene);
    CHECK(slots.save(out));
  }
}

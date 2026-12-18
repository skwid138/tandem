// Recovering from a content error without a restart: Enter on the error
// screen tries again, once per press, after asking each storage to refresh
// (a re-inserted SD card needs a remount). A failed load or a retry never
// writes, clears or resets a save, and progress resumes once the problem is
// fixed.

#include <doctest.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "save.hpp"
#include "support.hpp"
#include "tandem/game.hpp"

using namespace tandem;
using namespace tandem::test;

namespace {

const Game::Options kMini{"mini", "solo"};
const std::string kSlot0 = "mini/slot0/solo.sav";
const std::string kSlot1 = "mini/slot1/solo.sav";
const std::vector<std::string> kLamp = {"lamp"};

bool onError(const Game& g) { return g.snapshot().screen == "error"; }

bool shows(const Game& g, const std::string& text) { return flatText(g).find(text) != std::string::npos; }

std::uint64_t sequenceIn(const std::string& record) {
  detail::SaveRecord r;
  return detail::decodeSaveRecord(record, "mini", "solo", r) ? r.sequence : 0;
}

}  // namespace

TEST_CASE("missing content, then corrected: Enter on the error screen loads it") {
  MemoryStorage content = miniContent();
  const std::string adventure = content.files["mini/adventure.toml"];
  content.files.erase("mini/adventure.toml");
  MemoryStorage saves;
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  CHECK(g.snapshot().error == "mini/adventure.toml: file not found");
  CHECK(g.screenText().find("Fix it, then Enter: try again") != std::string::npos);

  press(g, Key::Enter);
  CHECK(onError(g));
  CHECK(g.snapshot().error == "mini/adventure.toml: file not found");
  CHECK(shows(g, "Still failing after 1 retry."));
  press(g, Key::Enter);
  CHECK(shows(g, "Still failing after 2 retries."));

  content.files["mini/adventure.toml"] = adventure;
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
  CHECK(saves.writes == 0);
}

TEST_CASE("corrupt content, then corrected: the saved progress resumes and the saves are untouched") {
  MemoryStorage content = miniContent();
  MemoryStorage saves;
  {
    Game g(content, saves, kMini);
    REQUIRE(chooseAction(g, "Take the lamp"));  // save 1, slot 0
  }
  const std::map<std::string, std::string> saved = saves.files;
  const int writes = saves.writes;
  const std::string good = content.files["mini/solo.toml"];
  content.files["mini/solo.toml"] = "[scenes.hall\n";

  Game g(content, saves, kMini);  // switched on with the broken file
  REQUIRE(onError(g));
  CHECK(g.snapshot().error.find(roleError("mini/solo.toml, line 1:")) == 0);
  for (int i = 0; i < 3; ++i) {
    press(g, Key::Enter);
  }
  CHECK(onError(g));
  CHECK(g.snapshot().error.find(roleError("mini/solo.toml, line 1:")) == 0);
  CHECK(saves.files == saved);
  CHECK(saves.writes == writes);

  content.files["mini/solo.toml"] = good;
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items == kLamp);
  CHECK(saves.files == saved);  // loading wrote nothing
  // The next save follows the saved record: the other slot, the next number.
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  CHECK(sequenceIn(saves.files[kSlot1]) == 2);
  CHECK(saves.files[kSlot0] == saved.at(kSlot0));
}

TEST_CASE("a failed retry stays on the error screen with the problem as it is now") {
  MemoryStorage content = miniContent("format = 2\n");
  MemoryStorage saves;
  Game g(content, saves, kMini);
  REQUIRE(g.snapshot().error == "mini/adventure.toml, line 1: unsupported format 2 (this engine reads format 1)");
  // adventure.toml is fixed, but now the role file is broken.
  content.files["mini/adventure.toml"] = kMiniAdventure;
  content.files["mini/solo.toml"] = "[scenes]\n";
  press(g, Key::Enter);
  CHECK(onError(g));
  CHECK(g.snapshot().error.find(roleFile("mini/solo.toml")) == 0);
  CHECK(shows(g, roleFile("mini/solo.toml")));
  CHECK_FALSE(shows(g, "unsupported format"));
  CHECK(shows(g, "Still failing after 1 retry."));
  CHECK(g.screenText().find("Fix it, then Enter: try again") != std::string::npos);
}

TEST_CASE("only Enter retries, once per press; time and other keys never do") {
  MemoryStorage files = miniContent("format = 2\n");
  RemovableStorage content(files);  // counts refreshes
  MemoryStorage savesFiles;
  RemovableStorage saves(savesFiles);
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  const int reads = files.reads;
  g.tick(10000000);
  for (Key k : {Key::Up, Key::Down, Key::Left, Key::Right, Key::Escape, Key::Backspace, Key::Tab}) {
    press(g, k);
  }
  type(g, "1ir;./,` ");
  g.tick(10000000);
  CHECK(onError(g));
  CHECK(files.reads == reads);
  CHECK(content.refreshes == 0);
  CHECK(saves.refreshes == 0);

  press(g, Key::Enter);
  CHECK(content.refreshes == 1);
  CHECK(saves.refreshes == 1);
  CHECK(files.reads == reads + 1);  // adventure.toml, once
  press(g, Key::Enter);
  CHECK(content.refreshes == 2);
  CHECK(saves.refreshes == 2);
  CHECK(files.reads == reads + 2);
  CHECK(saves.writes == 0);
}

TEST_CASE("a card pulled and put back: Enter remounts it, then loads; nothing is read while it is out") {
  MemoryStorage card = miniContent();
  RemovableStorage sd(card);
  {
    Game g(sd, sd, kMini);  // content and saves on one card, as on the device
    REQUIRE(chooseAction(g, "Take the lamp"));
  }
  const std::map<std::string, std::string> before = card.files;
  sd.pull();
  Game g(sd, sd, kMini);  // switched on without the card
  REQUIRE(onError(g));
  CHECK(g.snapshot().error == "mini/adventure.toml: the file can't be read");

  const int reads = card.reads;
  press(g, Key::Enter);
  CHECK(onError(g));
  CHECK(sd.refreshes == 1);  // one storage object: refreshed once, not twice
  CHECK(card.reads == reads);  // the refresh failed: nothing was read
  CHECK(g.snapshot().error ==
        "Can't reach the adventure's files: the card or folder that holds them isn't available.");
  CHECK(shows(g, "Still failing after 1 retry."));

  sd.insert();  // back in, but the old mount is stale until a refresh
  press(g, Key::Enter);
  CHECK(sd.refreshes == 2);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items == kLamp);
  CHECK(card.files == before);
  CHECK(sd.writes == 1);  // only the save made before the card was pulled
}

TEST_CASE("saves that can't be read hold the role on the error screen instead of starting it fresh") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  RemovableStorage saves(card);
  {
    Game g(content, saves, kMini);
    REQUIRE(chooseAction(g, "Take the lamp"));
  }
  const std::map<std::string, std::string> before = card.files;
  const int writes = saves.writes;

  SUBCASE("a stale mount: the retry's refresh fixes it") {
    saves.pull();
    saves.insert();
    Game g(content, saves, kMini);
    REQUIRE(onError(g));
    CHECK(g.snapshot().error ==
          "Save file mini/slot0/solo.sav can't be read. Your saved progress is left untouched until it can be.");
    CHECK(g.snapshot().sceneId.empty());  // no role is being played
    press(g, Key::Enter);
    CHECK(saves.refreshes == 1);
    CHECK(g.snapshot().screen == "scene");
    CHECK(g.snapshot().items == kLamp);
  }
  SUBCASE("the saves' card is out: retries fail until it is back") {
    saves.pull();
    Game g(content, saves, kMini);
    REQUIRE(onError(g));
    press(g, Key::Enter);
    CHECK(onError(g));
    CHECK(g.snapshot().error == "Can't reach the saves: the card or folder that holds them isn't available.");
    // Nothing is playable, so nothing can be saved over the progress.
    press(g, Key::Escape);
    type(g, "1");
    CHECK(onError(g));
    saves.insert();
    press(g, Key::Enter);
    CHECK(g.snapshot().screen == "scene");
    CHECK(g.snapshot().items == kLamp);
  }
  CHECK(card.files == before);
  CHECK(saves.writes == writes);
}

TEST_CASE("progress held in memory survives failed retries and comes back once the content loads") {
  // The card refuses every save, so the lamp is held in memory only: a role
  // resumed from the card would come back without it.
  struct Breakage {
    const char* name;
    const char* file;    // replaced by `broken`; nullptr: pull the card
    const char* broken;
  };
  const Breakage breakages[] = {
      {"the role file broken", "mini/solo.toml", "x = ["},
      {"adventure.toml broken", "mini/adventure.toml", "id = ["},
      {"the content card out (the refresh fails)", nullptr, nullptr},
  };
  for (const Breakage& b : breakages) {
    const std::string name = b.name;
    CAPTURE(name);
    MemoryStorage files = miniContent();
    RemovableStorage content(files);
    MemoryStorage card;
    FaultyStorage saves(card);
    Game g(content, saves, kMini);
    saves.failAllWrites = true;
    REQUIRE(chooseAction(g, "Take the lamp"));  // in memory only: the save failed
    std::string good;
    if (b.file == nullptr) {
      content.pull();
    } else {
      good = files.files[b.file];
      files.files[b.file] = b.broken;
    }
    g.reloadContent();
    REQUIRE(onError(g));
    press(g, Key::Enter);
    press(g, Key::Enter);
    CHECK(onError(g));
    if (b.file == nullptr) {
      content.insert();
    } else {
      files.files[b.file] = good;
    }
    press(g, Key::Enter);
    CHECK(g.snapshot().screen == "scene");
    CHECK(g.snapshot().items == kLamp);
    CHECK(card.files.empty());
  }
}

TEST_CASE("after a reload changes the adventure id, the role loads like a first start from that id's saves") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, kMini);
  REQUIRE(chooseAction(g, "Take the lamp"));  // mini/slot0, sequence 1
  const std::string mini = card.files[kSlot0];
  // The adventure is renamed, and "renamed" already has progress: sequence 7.
  detail::PortableState there;
  there.scene = "hall";
  const std::string seven = detail::encodeSaveRecord(7, "renamed", "solo", there);
  card.files["renamed/slot0/solo.sav"] = seven;
  content.files["mini/adventure.toml"] = replaced(kMiniAdventure, "id = \"mini\"", "id = \"renamed\"");
  saves.readFilter = [](const std::string& p, const ReadResult& d) {
    return p.rfind("renamed/", 0) == 0 ? statusRead(ReadResult::Status::Failed) : d;
  };
  g.reloadContent();
  REQUIRE(onError(g));
  CHECK(g.snapshot().error ==
        "Save file renamed/slot0/solo.sav can't be read. Your saved progress is left untouched until it can be.");
  press(g, Key::Enter);  // still unreadable
  CHECK(onError(g));

  saves.readFilter = nullptr;
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());  // renamed's own progress: the lamp stays under "mini"
  REQUIRE(chooseAction(g, "Take the lamp"));
  CHECK(g.screenText().find("Saving failed") == std::string::npos);
  detail::SaveRecord r;
  REQUIRE(detail::decodeSaveRecord(card.files["renamed/slot1/solo.sav"], "renamed", "solo", r));
  CHECK(r.sequence == 8);
  CHECK(card.files["renamed/slot0/solo.sav"] == seven);
  CHECK(card.files[kSlot0] == mini);
}

// Every way a load can fail, after a restart and after a reload: retries
// while it is broken leave the saves byte for byte as they were, and once it
// is fixed the progress resumes and the next save follows the newest record.
TEST_CASE("saves are byte-identical across failed loads and retries, and progress resumes after the fix") {
  struct World {
    MemoryStorage contentFiles = miniContent();
    MemoryStorage saveFiles;
    RemovableStorage content{contentFiles};
    RemovableStorage saves{saveFiles};
  };
  struct Breakage {
    const char* name;
    std::function<void(World&)> breakIt;
    std::function<void(World&)> fixIt;
  };
  const std::string adventure = kMiniAdventure;
  const std::string role = kMiniRole;
  const Breakage breakages[] = {
      {"adventure.toml missing", [](World& w) { w.contentFiles.files.erase("mini/adventure.toml"); },
       [&](World& w) { w.contentFiles.files["mini/adventure.toml"] = adventure; }},
      {"adventure.toml not TOML", [](World& w) { w.contentFiles.files["mini/adventure.toml"] = "id = ["; },
       [&](World& w) { w.contentFiles.files["mini/adventure.toml"] = adventure; }},
      {"an unknown format", [](World& w) { w.contentFiles.files["mini/adventure.toml"] = "format = 9\n"; },
       [&](World& w) { w.contentFiles.files["mini/adventure.toml"] = adventure; }},
      {"the role removed",
       [&](World& w) { w.contentFiles.files["mini/adventure.toml"] = replaced(adventure, "id = \"solo\"", "id = \"duo\""); },
       [&](World& w) { w.contentFiles.files["mini/adventure.toml"] = adventure; }},
      {"the role file missing", [](World& w) { w.contentFiles.files.erase("mini/solo.toml"); },
       [&](World& w) { w.contentFiles.files["mini/solo.toml"] = role; }},
      {"the role file not TOML", [](World& w) { w.contentFiles.files["mini/solo.toml"] = "[scenes.hall"; },
       [&](World& w) { w.contentFiles.files["mini/solo.toml"] = role; }},
      {"a scene that doesn't exist",
       [&](World& w) { w.contentFiles.files["mini/solo.toml"] = replaced(role, "goto = \"out\"", "goto = \"nowhere\""); },
       [&](World& w) { w.contentFiles.files["mini/solo.toml"] = role; }},
      {"the content card out", [](World& w) { w.content.pull(); }, [](World& w) { w.content.insert(); }},
      {"the saves card out", [](World& w) { w.saves.pull(); }, [](World& w) { w.saves.insert(); }},
  };
  for (const Breakage& b : breakages) {
    for (const bool restart : {true, false}) {
      const std::string name = b.name;
      CAPTURE(name);
      CAPTURE(restart);
      World w;
      auto g = std::make_unique<Game>(w.content, w.saves, kMini);
      REQUIRE(chooseAction(*g, "Take the lamp"));  // save 1, slot 0
      const std::map<std::string, std::string> saved = w.saveFiles.files;
      const int writes = w.saves.writes;

      b.breakIt(w);
      if (restart) {
        g = std::make_unique<Game>(w.content, w.saves, kMini);
      } else {
        g->reloadContent();
      }
      REQUIRE(onError(*g));
      for (int i = 0; i < 3; ++i) {
        press(*g, Key::Enter);
        CHECK(onError(*g));
      }
      CHECK(w.saveFiles.files == saved);
      CHECK(w.saves.writes == writes);

      b.fixIt(w);
      press(*g, Key::Enter);
      CHECK(g->snapshot().screen == "scene");
      CHECK(g->snapshot().sceneId == "hall");
      CHECK(g->snapshot().items == kLamp);
      CHECK(w.saveFiles.files == saved);
      REQUIRE(chooseAction(*g, "Open the door"));
      answerPrompt(*g, "open");
      CHECK(g->snapshot().sceneId == "out");
      CHECK(sequenceIn(w.saveFiles.files[kSlot1]) == 2);
      CHECK(w.saveFiles.files[kSlot0] == saved.at(kSlot0));
    }
  }
}

// ---- a card pulled mid-game ------------------------------------------------

namespace {

const Game::Options kArchivist{"example", "archivist"};

// Leaves any message screens, then says whether the footer warns that a
// save failed.
bool warnsSaveFailed(Game& g) {
  g.tick(1000000);
  for (int guard = 0; guard < 10 && g.snapshot().screen == "message"; ++guard) {
    press(g, Key::Enter);
    g.tick(1000000);
  }
  return g.screenText().find("Saving failed! Progress may be lost.") != std::string::npos;
}

}  // namespace

TEST_CASE("a card pulled mid-game and put back: the next save refreshes it once, and saving works again") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  RemovableStorage saves(card);
  Game g(content, saves, kArchivist);
  REQUIRE(chooseAction(g, "Walk to the stacks"));  // save 1
  CHECK(saves.refreshes == 0);

  saves.pull();
  REQUIRE(chooseAction(g, "Open the botany book"));  // save 2 fails
  CHECK(warnsSaveFailed(g));
  CHECK(saves.refreshes == 0);  // only an attempt after a failed save refreshes
  const int writes = saves.writes;
  REQUIRE(chooseAction(g, "Return to the reading room"));  // still out: one refresh, nothing written
  CHECK(saves.refreshes == 1);
  CHECK(saves.writes == writes);
  CHECK(warnsSaveFailed(g));
  // Looking around, the inventory and time are not save attempts.
  type(g, "i");
  press(g, Key::Escape);
  g.tick(10000000);
  CHECK(saves.refreshes == 1);

  saves.insert();  // back in, but the old mount is stale
  REQUIRE(chooseAction(g, "Try the cabinet dials"));
  answerPrompt(g, "4127");  // one refresh remounts it, and the save works
  CHECK(saves.refreshes == 2);
  CHECK_FALSE(warnsSaveFailed(g));
  REQUIRE(chooseAction(g, "Try the drawer's letter wheels"));
  answerPrompt(g, "roots");
  CHECK(saves.refreshes == 2);  // saving works again: no more refreshes
  Game resumed(content, card, kArchivist);
  CHECK(resumed.snapshot().sceneId == "drawer");
  CHECK(resumed.snapshot().items == std::vector<std::string>{"note"});
}

TEST_CASE("a refresh that says the card is still out means nothing is read or written") {
  // Storage::refresh(): "Returns false if the medium is still unavailable:
  // the engine then reads nothing." This backend could read and write all
  // the same, so the engine's obedience shows.
  struct Unreachable : Storage {
    MemoryStorage& card;
    bool refreshes = true;
    bool writesFail = false;
    int reads = 0;
    int writes = 0;
    explicit Unreachable(MemoryStorage& c) : card(c) {}
    ReadResult read(const std::string& p, std::size_t n) override {
      ++reads;
      return card.read(p, n);
    }
    bool write(const std::string& p, const std::string& d) override {
      ++writes;
      return !writesFail && card.write(p, d);
    }
    bool refresh() override { return refreshes; }
  };
  MemoryStorage content = miniContent();
  MemoryStorage card;
  Unreachable saves(card);
  Game g(content, saves, kMini);
  saves.writesFail = true;
  REQUIRE(chooseAction(g, "Take the lamp"));  // fails: the next attempt refreshes first
  saves.writesFail = false;
  saves.refreshes = false;
  const int reads = saves.reads;
  const int writes = saves.writes;
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  CHECK(saves.reads == reads);
  CHECK(saves.writes == writes);
  CHECK(g.screenText().find("Saving failed! Progress may be lost.") != std::string::npos);
}

TEST_CASE("starting over after a failed save refreshes the card first, too") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  RemovableStorage saves(card);
  Game g(content, saves, kArchivist);
  REQUIRE(chooseAction(g, "Walk to the stacks"));
  saves.pull();
  REQUIRE(chooseAction(g, "Open the botany book"));  // fails
  saves.insert();  // stale until refreshed
  CHECK(g.resetProgress());
  CHECK(saves.refreshes == 1);
  CHECK(g.snapshot().sceneId == "reading_room");
  Game resumed(content, card, kArchivist);
  CHECK(resumed.snapshot().sceneId == "reading_room");
}

// ---- unreadable saves: a deliberate way out ---------------------------------

namespace {

// Reads of `path` fail while it still holds `bad`: a damaged file that the
// card replaces once it is written again.
std::function<ReadResult(const std::string&, const ReadResult&)> failWhileUnchanged(MemoryStorage& card,
                                                                                    const std::string& path,
                                                                                    const std::string& bad) {
  return [&card, path, bad](const std::string& p, const ReadResult& d) {
    const auto it = card.files.find(p);
    return p == path && it != card.files.end() && it->second == bad ? statusRead(ReadResult::Status::Failed) : d;
  };
}

}  // namespace

TEST_CASE("unreadable saves don't lock the role out: Esc, Restart this role and a confirmation start it over") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  {
    Game g(content, card, kMini);
    REQUIRE(chooseAction(g, "Take the lamp"));  // slot 0 only
  }
  const std::string bad = card.files[kSlot0];
  FaultyStorage saves(card);
  saves.readFilter = failWhileUnchanged(card, kSlot0, bad);
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  CHECK(g.screenText().find("Enter: try again  Esc: menu  ;/.") != std::string::npos);
  press(g, Key::Enter);  // a retry still can't read it
  CHECK(onError(g));

  press(g, Key::Escape);
  CHECK(g.snapshot().screen == "menu");
  CHECK(g.screenText().rfind("Menu\n1. Back\n2. Restart this role\n\n", 0) == 0);
  press(g, Key::Enter);  // Continue: back to the error as it was
  CHECK(onError(g));
  CHECK(g.snapshot().error.find("Save file mini/slot0/solo.sav can't be read.") == 0);
  press(g, Key::Escape);
  press(g, Key::Escape);  // the menu's Escape goes back too
  CHECK(onError(g));

  press(g, Key::Escape);
  type(g, "2");
  CHECK(shows(g, "Start this role over from the beginning?"));
  // Nothing is being played here, so the way out is "back".
  CHECK(g.screenText().find("Enter: start over  Esc: back") != std::string::npos);
  press(g, Key::Escape);  // not confirmed
  CHECK(g.snapshot().screen == "menu");
  CHECK(saves.writes == 0);
  CHECK(card.files[kSlot0] == bad);

  type(g, "2");
  press(g, Key::Enter);  // confirmed
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
  CHECK(g.snapshot().items.empty());
  CHECK(saves.writes == 2);  // the fresh state, in both slots
  Game resumed(content, card, kMini);
  CHECK(resumed.snapshot().screen == "scene");
  CHECK(resumed.snapshot().items.empty());
}

TEST_CASE("if the fresh state can't be written either, the error says the card has a problem and names the file") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  {
    Game g(content, card, kMini);
    REQUIRE(chooseAction(g, "Take the lamp"));
  }
  FaultyStorage saves(card);
  saves.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot0 ? statusRead(ReadResult::Status::Failed) : d;
  };
  saves.failAllWrites = true;  // nothing takes the fresh state
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  type(g, "2");
  press(g, Key::Enter);
  CHECK(onError(g));
  CHECK(g.snapshot().error ==
        "The card or folder holding the saves has a problem: mini/slot0/solo.sav can't be read or written, so "
        "this role can't start over. Check it on a computer.");
  CHECK(g.screenText().find("Enter: try again  Esc: menu") != std::string::npos);  // still offered
  CHECK(g.snapshot().sceneId.empty());
}

TEST_CASE("a slot that never reads, even rewritten, can't be restarted over: the error names it") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  {
    Game g(content, card, kMini);
    REQUIRE(chooseAction(g, "Take the lamp"));
  }
  FaultyStorage saves(card);
  saves.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot0 ? statusRead(ReadResult::Status::Failed) : d;  // even once rewritten
  };
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  type(g, "2");
  press(g, Key::Enter);
  // Slot 0 may still hold the lamp, for all the game can tell: the restart
  // isn't done, and the screen says why.
  CHECK(onError(g));
  CHECK(g.snapshot().error ==
        "The card or folder holding the saves has a problem: mini/slot0/solo.sav can't be read or written, so "
        "this role can't start over. Check it on a computer.");
  CHECK(g.snapshot().sceneId.empty());
  // The restart stopped at slot 0: slot 1 wasn't given a fresh state to be
  // offered as a save that can be read (review round 5, U1).
  CHECK(card.files.count(kSlot1) == 0);
  press(g, Key::Enter);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  CHECK(g.screenText().rfind("Menu\n1. Back\n2. Restart this role\n\n", 0) == 0);
}

TEST_CASE("a restart over unreadable saves is done only when no old progress is left to come back") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  {
    Game g(content, card, kMini);
    REQUIRE(chooseAction(g, "Take the lamp"));  // slot 0, sequence 1
    REQUIRE(chooseAction(g, "Open the door"));
    answerPrompt(g, "open");  // slot 1, sequence 2: the ending
  }
  const std::map<std::string, std::string> old = card.files;
  FaultyStorage saves(card);
  // Neither slot can be read until it is rewritten.
  saves.readFilter = [&card, old](const std::string& p, const ReadResult& d) {
    const auto now = card.files.find(p);
    const auto was = old.find(p);
    return now != card.files.end() && was != old.end() && now->second == was->second
               ? statusRead(ReadResult::Status::Failed)
               : d;
  };
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  type(g, "2");

  SUBCASE("the write to slot 1 never reaches it: not started over, and the error names it") {
    saves.fault = {saves.writes + 2, 0, true, false, false};
    press(g, Key::Enter);  // confirmed
    CHECK(onError(g));
    CHECK(g.snapshot().error.find("has a problem: mini/slot1/solo.sav can't be read or written") !=
          std::string::npos);
    CHECK(card.files[kSlot1] == old.at(kSlot1));
    // A retry: slot 0, holding the fresh start, is the save that can be
    // read, and the confirmation says what it is (review round 5, N1).
    press(g, Key::Enter);
    REQUIRE(onError(g));
    press(g, Key::Escape);
    type(g, "2");
    CHECK(shows(g, "It may be from an earlier point than the one that can't. That save is the role's starting "
                   "point. mini/slot1/solo.sav can't be read"));
    press(g, Key::Escape);
    press(g, Key::Escape);
    // Once slot 1 reads again, the progress is as it was, as reported.
    Game later(content, card, kMini);
    CHECK(later.snapshot().screen == "ending");
  }
  SUBCASE("the write to slot 1 tears and says so: not done, and the error says slot 0 holds the fresh start") {
    // A failed write's slot counts as cleared only if the write said it
    // landed (review round 5, P4); the error says what is on the card.
    saves.fault = {saves.writes + 2, 30, false, false, false};
    press(g, Key::Enter);  // confirmed
    CHECK(onError(g));
    CHECK(g.snapshot().error ==
          "The card or folder holding the saves has a problem: mini/slot1/solo.sav can't be read or written, so "
          "this role can't start over. Check it on a computer. The other save file now holds the fresh start.");
    Game later(content, card, kMini);
    CHECK(later.snapshot().screen == "scene");
    CHECK(later.snapshot().sceneId == "hall");
    CHECK(later.snapshot().items.empty());
  }
}

TEST_CASE("a restart refused because the card is out refreshes it before the next save") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  RemovableStorage saves(card);
  Game g(content, saves, kMini);
  REQUIRE(chooseAction(g, "Take the lamp"));
  saves.pull();
  CHECK_FALSE(g.resetProgress());
  saves.insert();  // back, but stale
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  CHECK(saves.refreshes == 1);
  CHECK(g.screenText().find("Saving failed") == std::string::npos);
  Game resumed(content, card, kMini);
  CHECK(resumed.snapshot().screen == "ending");
}

TEST_CASE("a confirmed restart from the saves error refreshes the card before it reads or writes") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  RemovableStorage saves(card);
  {
    Game first(content, saves, kMini);
    REQUIRE(chooseAction(first, "Take the lamp"));
  }
  saves.pull();
  saves.insert();  // stale: the slots can't be read
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  type(g, "2");
  press(g, Key::Enter);  // Restart, confirmed
  CHECK(saves.refreshes == 1);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());
  Game resumed(content, card, kMini);
  CHECK(resumed.snapshot().items.empty());
}

TEST_CASE("the menu on an unreadable-saves error offers no other role, and a content error has no menu") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  saves.readFilter = [](const std::string& p, const ReadResult& d) {
    return p.find("/archivist.sav") != std::string::npos ? statusRead(ReadResult::Status::Failed) : d;
  };
  Game g(content, saves, Game::Options{"example", ""});
  type(g, "1");  // the archivist, chosen on the title screen
  REQUIRE(onError(g));
  press(g, Key::Escape);
  // Choosing another role here would drop any progress held only in memory.
  CHECK(g.screenText().rfind("Menu\n1. Back\n2. Restart this role\n\n", 0) == 0);
  press(g, Key::Escape);
  // A retry that now fails on the content shows a content error: no menu.
  content.files["example/archivist.toml"] = "x = [";
  press(g, Key::Enter);
  REQUIRE(onError(g));
  CHECK(g.snapshot().error.find(roleFile("example/archivist.toml")) == 0);
  press(g, Key::Escape);
  CHECK(onError(g));
  CHECK(g.screenText().find("Esc: menu") == std::string::npos);

  MemoryStorage broken = miniContent("format = 2\n");
  MemoryStorage none;
  Game e(broken, none, kMini);
  REQUIRE(onError(e));
  press(e, Key::Escape);
  CHECK(onError(e));
  CHECK(e.screenText().find("Esc: menu") == std::string::npos);
}

// ---- a save that can't be read beside one that can (review round 4, R1) ------

namespace {

// The lamp (slot 0, sequence 1), then the door to the ending (slot 1,
// sequence 2): the newest save is in slot 1.
MemoryStorage endingSaved(const MemoryStorage& content) {
  MemoryStorage card;
  MemoryStorage c = content;
  Game g(c, card, kMini);
  chooseAction(g, "Take the lamp");
  chooseAction(g, "Open the door");
  answerPrompt(g, "open");
  return card;
}

}  // namespace

TEST_CASE("a newest save that can't be read holds the role; the older one doesn't load in its place") {
  MemoryStorage content = miniContent();
  MemoryStorage card = endingSaved(content);
  const std::map<std::string, std::string> before = card.files;
  FaultyStorage saves(card);
  saves.readFilter = failWhileUnchanged(card, kSlot1, before.at(kSlot1));
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  CHECK(g.snapshot().error ==
        "Save file mini/slot1/solo.sav can't be read. Your saved progress is left untouched until it can be.");
  CHECK(g.snapshot().sceneId.empty());
  press(g, Key::Enter);  // still can't be read
  CHECK(onError(g));
  CHECK(saves.writes == 0);

  saves.readFilter = nullptr;  // it reads again: the newest progress resumes
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "ending");
  CHECK(card.files == before);
}

TEST_CASE("Use the save that can still be read asks, names the file, then plays on and replaces it") {
  MemoryStorage content = miniContent();
  MemoryStorage card = endingSaved(content);
  const std::map<std::string, std::string> before = card.files;
  // Slot 1 can't be read until it is written again (the replay below writes
  // the very same bytes); refreshes are counted.
  struct DamagedSlot1 : Storage {
    MemoryStorage& card;
    bool replaced = false;
    int refreshes = 0;
    int writes = 0;
    explicit DamagedSlot1(MemoryStorage& c) : card(c) {}
    ReadResult read(const std::string& p, std::size_t n) override {
      return p == kSlot1 && !replaced ? statusRead(ReadResult::Status::Failed) : card.read(p, n);
    }
    bool write(const std::string& p, const std::string& d) override {
      ++writes;
      replaced = replaced || p == kSlot1;
      return card.write(p, d);
    }
    bool refresh() override {
      ++refreshes;
      return true;
    }
  } saves(card);
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  CHECK(g.screenText().rfind("Menu\n1. Back\n2. Use the save that can still be read\n3. Restart this role\n\n", 0) == 0);
  type(g, "2");
  CHECK(shows(g, "Play on from the save that can still be read? It may be from an earlier point than the one that "
                 "can't. mini/slot1/solo.sav can't be read: it will be "
                 "replaced, and any progress it holds will be lost."));
  CHECK(g.screenText().find("Enter: use that save  Esc: back") != std::string::npos);
  CHECK_FALSE(shows(g, "starting point"));  // the lamp's save
  press(g, Key::Escape);  // not confirmed
  CHECK(g.snapshot().screen == "menu");
  CHECK(saves.writes == 0);

  type(g, "2");
  press(g, Key::Enter);  // confirmed: the card is remounted, then read
  CHECK(saves.refreshes == 1);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
  CHECK(g.snapshot().items == kLamp);  // slot 0's save
  CHECK(saves.writes == 0);  // nothing replaced until the next save
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  CHECK(g.screenText().find("Saving failed") == std::string::npos);
  CHECK(card.files[kSlot0] == before.at(kSlot0));
  CHECK(sequenceIn(card.files[kSlot1]) == 2);  // the unreadable file, replaced
  Game later(content, card, kMini);
  CHECK(later.snapshot().screen == "ending");
}

TEST_CASE("Use the save that can still be read replaces only what its confirmation named") {
  // Review round 5, P1 (the reviewer's PROBE C and C2): the confirmation
  // named one slot; by the time it was confirmed the card had changed, and
  // the slot that was then failing, never named, was replaced.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  detail::PortableState lamp;
  lamp.scene = "hall";
  lamp.items = {"lamp"};
  card.files[kSlot0] = detail::encodeSaveRecord(2, "mini", "solo", lamp);  // the newer
  detail::PortableState hall;
  hall.scene = "hall";
  card.files[kSlot1] = detail::encodeSaveRecord(1, "mini", "solo", hall);
  FaultyStorage saves(card);
  std::string failing = kSlot1;
  saves.readFilter = [&failing](const std::string& p, const ReadResult& d) {
    return p == failing ? statusRead(ReadResult::Status::Failed) : d;
  };
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  type(g, "2");
  REQUIRE(shows(g, "mini/slot1/solo.sav can't be read"));

  SUBCASE("an intermittent card: the newer slot fails instead") {
    failing = kSlot0;
  }
  SUBCASE("another card goes in, failing on the same slot") {
    detail::PortableState b;
    b.scene = "out";
    b.flags = {"door_open"};
    card.files[kSlot0] = detail::encodeSaveRecord(5, "mini", "solo", b);
  }
  const auto before = card.files;
  press(g, Key::Enter);  // confirmed: but not what it named
  CHECK(onError(g));
  CHECK(g.snapshot().error.find("can't be read. Your saved progress is left untouched until it can be.") !=
        std::string::npos);
  CHECK(g.snapshot().sceneId.empty());
  CHECK(card.files == before);
  CHECK(saves.writes == 0);
}

TEST_CASE("Use the save that can still be read remounts the card once, even after a save had failed") {
  // Review round 5, P6 (the reviewer's N10): after a failed save the slots
  // are stale, and playFromReadable's own refresh must count for the role
  // it starts, not be followed by a second one.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  struct Card : Storage {
    MemoryStorage& files;
    bool writesFail = false;
    bool slot1Fails = false;
    int refreshes = 0;
    explicit Card(MemoryStorage& f) : files(f) {}
    ReadResult read(const std::string& p, std::size_t n) override {
      return slot1Fails && p == kSlot1 ? statusRead(ReadResult::Status::Failed) : files.read(p, n);
    }
    bool write(const std::string& p, const std::string& d) override { return !writesFail && files.write(p, d); }
    bool refresh() override {
      ++refreshes;
      return true;
    }
  } saves(card);
  Game g(content, saves, Game::Options{"mini", ""});
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));  // slot 0
  saves.writesFail = true;
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");  // fails: the slots are stale now
  press(g, Key::Escape);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another role"))));
  press(g, Key::Enter);  // leave without it
  REQUIRE(g.snapshot().screen == "title");
  saves.writesFail = false;
  detail::PortableState out;
  out.scene = "out";
  card.files[kSlot1] = detail::encodeSaveRecord(2, "mini", "solo", out);
  saves.slot1Fails = true;
  type(g, "1");  // stale: remounted once, then the slots read; slot 1 can't be
  REQUIRE(onError(g));
  const int refreshes = saves.refreshes;
  press(g, Key::Escape);
  type(g, "2");
  press(g, Key::Enter);  // confirmed
  CHECK(g.snapshot().screen == "scene");
  CHECK(saves.refreshes == refreshes + 1);
}

TEST_CASE("the save that can still be read is offered only on a saves error, not a content error after it") {
  // Review round 5, P6 (N19): a retry that fails on the content shows a
  // content error, whose menu must not offer the readable save.
  MemoryStorage content;
  addAdventure(content, "mini", "mini", "Mini");
  MemoryStorage card = endingSaved(miniContent());
  FaultyStorage saves(card);
  saves.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;
  };
  Game g(content, saves, Game::Options{"", "", true});
  type(g, "1");
  type(g, "1");
  REQUIRE(onError(g));
  press(g, Key::Escape);
  REQUIRE(menuNumber(g, "Use the save that can still be read") == 2);
  press(g, Key::Escape);
  content.files["mini/solo.toml"] = "[";
  press(g, Key::Enter);  // a retry: now the role file is broken
  REQUIRE(onError(g));
  REQUIRE(g.snapshot().error.find(roleFile("mini/solo.toml")) == 0);
  press(g, Key::Escape);
  CHECK(menuNumber(g, "Use the save that can still be read") == 0);
  CHECK(menuNumber(g, "Choose another adventure") > 0);
}

TEST_CASE("the readable save is offered only when there is one") {
  MemoryStorage content = miniContent();
  MemoryStorage card = endingSaved(content);
  FaultyStorage saves(card);
  saves.readFilter = [](const std::string&, const ReadResult&) { return statusRead(ReadResult::Status::Failed); };
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  CHECK(g.screenText().rfind("Menu\n1. Back\n2. Restart this role\n\n", 0) == 0);
}

TEST_CASE("Restart this role from that error starts over in both slots") {
  MemoryStorage content = miniContent();
  MemoryStorage card = endingSaved(content);
  FaultyStorage saves(card);
  saves.readFilter = failWhileUnchanged(card, kSlot1, card.files[kSlot1]);
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  type(g, "3");
  CHECK(shows(g, "Start this role over from the beginning?"));
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());
  Game later(content, card, kMini);
  CHECK(later.snapshot().sceneId == "hall");
  CHECK(later.snapshot().items.empty());
}


TEST_CASE("a restart that fails on the unreadable save leaves the readable one untouched, and still offered") {
  // Review round 5, U1: the restart wrote the fresh state over the readable
  // save first, then failed on the unreadable one; "Play from the last
  // readable save" then played the fresh state. The readable save is now
  // written last.
  MemoryStorage content = miniContent();
  MemoryStorage card = endingSaved(content);
  const std::string lamp = card.files[kSlot0];
  FaultyStorage saves(card);
  saves.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;  // even once rewritten
  };
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  type(g, "3");
  press(g, Key::Enter);  // Restart: slot 1 still can't be read, so not done
  REQUIRE(onError(g));
  CHECK(g.snapshot().error ==
        "The card or folder holding the saves has a problem: mini/slot1/solo.sav can't be read or written, so "
        "this role can't start over. Check it on a computer. The newest save that could be read is unchanged, "
        "but what this file holds now is unknown.");
  CHECK(card.files[kSlot0] == lamp);
  press(g, Key::Escape);
  CHECK(g.screenText().rfind("Menu\n1. Back\n2. Use the save that can still be read\n3. Restart this role\n\n", 0) == 0);
  type(g, "2");
  press(g, Key::Enter);  // Use the save that can still be read: the lamp, not the fresh state
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items == kLamp);
}

// ---- saves changed behind the game's back (review round 4, R2) ----------------

TEST_CASE("a card holding only this game's own writes is never taken for a changed one") {
  // Review round 5, P2 (PROBE A3): the lamp's save landed but reported
  // failure; the ending's save was refused before reaching the card. Leaving
  // must save, not say the files changed.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, Game::Options{"mini", ""});
  type(g, "1");
  saves.fault = {saves.writes + 1, 100000, false, false, false};
  REQUIRE(chooseAction(g, "Take the lamp"));
  saves.failAllWrites = true;
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  saves.failAllWrites = false;
  REQUIRE(g.snapshot().screen == "ending");
  press(g, Key::Escape);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another role"))));
  CHECK(g.snapshot().screen == "title");  // saved on the way out
  Game later(content, card, kMini);
  CHECK(later.snapshot().screen == "ending");
}

TEST_CASE("another card put in mid-game is never saved over; leaving says why, and the role then loads that card") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  RemovableStorage saves(card);
  Game g(content, saves, Game::Options{"mini", ""});
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));  // card A: slot 0, sequence 1
  saves.pull();
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");  // fails: the ending is in memory only
  REQUIRE(g.snapshot().screen == "ending");

  // Card B goes in: the same adventure and role, its own progress.
  detail::PortableState b;
  b.scene = "hall";
  b.flags = {"from_b"};
  card.files.clear();
  card.files[kSlot0] = detail::encodeSaveRecord(4, "mini", "solo", b);
  const std::map<std::string, std::string> cardB = card.files;
  saves.insert();

  // A reload keeps the ending in memory, and writes nothing.
  g.reloadContent();
  REQUIRE(g.snapshot().screen == "ending");
  CHECK(card.files == cardB);

  // Leaving tries to save once more: card B's slots aren't the ones this
  // role loaded, so nothing is written, and the question says why.
  press(g, Key::Escape);
  REQUIRE(menuNumber(g, "Choose another role") > 0);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another role"))));
  CHECK(g.snapshot().screen == "menu");
  CHECK(shows(g, "Your latest progress isn't saved: this role's save files are no longer the ones this game "
                 "loaded or saved. "
                 "Leave without it? It will be lost."));
  CHECK(card.files == cardB);
  press(g, Key::Enter);  // leave anyway
  REQUIRE(g.snapshot().screen == "title");
  type(g, "1");  // the role loads what card B holds
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().flags == std::vector<std::string>{"from_b"});
  CHECK(g.snapshot().items.empty());
  REQUIRE(chooseAction(g, "Take the lamp"));  // and saves follow card B's record
  CHECK(sequenceIn(card.files[kSlot1]) == 5);
  CHECK(card.files[kSlot0] == cardB.at(kSlot0));
}

TEST_CASE("after an id change into saves that can't be read, Restart this role still writes over them") {
  // The slots were open, and could save, for the old id: opening the new
  // id's must close them, or a restart would be refused as an ordinary one.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, kMini);
  REQUIRE(chooseAction(g, "Take the lamp"));
  detail::PortableState there;
  there.scene = "hall";
  const std::string seven = detail::encodeSaveRecord(7, "renamed", "solo", there);
  card.files["renamed/slot0/solo.sav"] = seven;
  saves.readFilter = failWhileUnchanged(card, "renamed/slot0/solo.sav", seven);
  content.files["mini/adventure.toml"] = replaced(kMiniAdventure, "id = \"mini\"", "id = \"renamed\"");
  g.reloadContent();
  REQUIRE(onError(g));
  press(g, Key::Escape);
  CHECK(g.screenText().rfind("Menu\n1. Back\n2. Restart this role\n\n", 0) == 0);
  type(g, "2");
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());
  CHECK(sequenceIn(card.files[kSlot0]) == 1);  // mini's progress is untouched
}

TEST_CASE("progress dropped by an id change is told truthfully, wherever the role then stands") {
  // Review round 5, U9: the notice said the role went on from the saves
  // under the new id even when there were none, or the role stopped on an
  // error. And the game no longer holds anything for the old id (U3).
  MemoryStorage content;
  addAdventure(content, "mini", "mini", "Mini");
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, Game::Options{"", "", true});  // the library: the error's menu leads out
  type(g, "1");
  type(g, "1");
  saves.failAllWrites = true;
  REQUIRE(chooseAction(g, "Take the lamp"));  // not saved
  content.files["mini/adventure.toml"] =
      replaced(content.files["mini/adventure.toml"], "id = \"mini\"", "id = \"renamed\"");

  SUBCASE("the new id has a save: play goes on from it") {
    detail::PortableState hall;
    hall.scene = "hall";
    hall.flags = {"door_open"};
    card.files["renamed/slot0/solo.sav"] = detail::encodeSaveRecord(3, "renamed", "solo", hall);
    g.reloadContent();
    REQUIRE(g.snapshot().screen == "message");
    CHECK(shows(g, "Progress that couldn't be saved was dropped: this adventure's id has changed. The role goes on "
                   "from the save kept under the new id."));
    press(g, Key::Enter);
    CHECK(g.snapshot().flags == std::vector<std::string>{"door_open"});
    CHECK(g.screenText().find("Saving failed") == std::string::npos);  // nothing unsaved is held now
  }
  SUBCASE("the new id has no saves: the role starts from the beginning, and says so") {
    g.reloadContent();
    REQUIRE(g.snapshot().screen == "message");
    CHECK(shows(g, "Progress that couldn't be saved was dropped: this adventure's id has changed. There are no "
                   "saves under the new id, so the role starts from the beginning."));
    press(g, Key::Enter);
    CHECK(g.snapshot().items.empty());
    CHECK(g.screenText().find("Saving failed") == std::string::npos);
  }
  SUBCASE("the new id's save file can't be decoded: one message says both") {
    card.files["renamed/slot0/solo.sav"] = "garbage";
    g.reloadContent();
    REQUIRE(g.snapshot().screen == "message");
    CHECK(shows(g, "Progress that couldn't be saved was dropped: this adventure's id has changed. Your saved "
                   "progress could not be read, so this role starts from the beginning."));
    press(g, Key::Enter);
    CHECK(g.snapshot().screen == "scene");
    CHECK(g.snapshot().items.empty());
  }
  SUBCASE("the new id's save file can't be read: the error says what was dropped, and leaving asks nothing") {
    card.files["renamed/slot0/solo.sav"] = "unreadable";
    saves.readFilter = [](const std::string& p, const ReadResult& d) {
      return p.rfind("renamed/", 0) == 0 ? statusRead(ReadResult::Status::Failed) : d;
    };
    g.reloadContent();
    REQUIRE(onError(g));
    CHECK(g.snapshot().error ==
          "Save file renamed/slot0/solo.sav can't be read. Your saved progress is left untouched until it can be. "
          "Progress that couldn't be saved was dropped: this adventure's id has changed.");
    // Nothing of the old id's is held any more, so there is nothing to
    // save, or to ask about, on the way out.
    const int writes = saves.writes;
    press(g, Key::Escape);
    g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another adventure"))));
    CHECK(g.snapshot().screen == "library");
    CHECK(saves.writes == writes);
  }
}

TEST_CASE("progress reported dropped by an id change never comes back, even with the old id back") {
  // The in-memory progress of the old id was dropped and the player told.
  // Here the new id's role file is broken, so the slots stay open for the
  // old id; changing the id back must still load the card, not the dropped
  // progress.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, kMini);
  saves.failAllWrites = true;
  REQUIRE(chooseAction(g, "Take the lamp"));  // not saved
  const std::string role = content.files["mini/solo.toml"];
  content.files["mini/solo.toml"] = "[";
  g.reloadContent();  // fails: the lamp is held in memory
  REQUIRE(onError(g));
  content.files["mini/adventure.toml"] = replaced(kMiniAdventure, "id = \"mini\"", "id = \"renamed\"");
  press(g, Key::Enter);  // the id has changed, and the role file is still broken
  REQUIRE(onError(g));
  CHECK(g.snapshot().error.find("Progress that couldn't be saved was dropped") != std::string::npos);
  content.files["mini/adventure.toml"] = kMiniAdventure;
  content.files["mini/solo.toml"] = role;
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());  // the card holds nothing for mini: the lamp was dropped
}

TEST_CASE("a role id change drops what couldn't be saved, says so, and leaves no stale failed save behind") {
  // Review round 5, U3: the role-gone branch dropped the progress silently,
  // and kept the failed-save flag, so the next role showed "Saving failed!".
  MemoryStorage content = miniContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, Game::Options{"mini", ""});
  type(g, "1");
  saves.failAllWrites = true;
  REQUIRE(chooseAction(g, "Take the lamp"));  // not saved
  saves.failAllWrites = false;
  content.files["mini/adventure.toml"] = replaced(kMiniAdventure, "id = \"solo\"", "id = \"duo\"");
  g.reloadContent();
  REQUIRE(g.snapshot().screen == "message");
  CHECK(shows(g, "Progress that couldn't be saved was dropped: its role is no longer in this adventure."));
  press(g, Key::Enter);
  REQUIRE(g.snapshot().screen == "title");
  type(g, "1");  // the role, now "duo": its own saves, none yet
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());
  CHECK(g.screenText().find("Saving failed") == std::string::npos);
}


// ---- every confirmed Restart may write over what the slots hold (round 5) ----

TEST_CASE("in a fixed-role game, Restart this role gets out of saves that changed, and saving resumes") {
  // Review round 5, P3 (the reviewer's PROBE A2 and A4): without a way to
  // leave the role, Restart was refused as a change too, and only switching
  // off would save again.
  for (const bool hadSave : {true, false}) {
    CAPTURE(hadSave);
    MemoryStorage content = miniContent();
    MemoryStorage card;
    Game g(content, card, kMini);
    if (hadSave) {
      REQUIRE(chooseAction(g, "Take the lamp"));  // slot 0, sequence 1
    }
    // Another copy of the game saves to the same folder.
    detail::PortableState other;
    other.scene = "hall";
    card.files[kSlot0] = detail::encodeSaveRecord(4, "mini", "solo", other);
    REQUIRE(chooseAction(g, "Open the door"));
    answerPrompt(g, "open");
    REQUIRE(g.screenText().find("Saving failed! Progress may be lost.") != std::string::npos);
    g.reloadContent();  // a retry keeps the progress in memory, and still can't save
    press(g, Key::Escape);
    g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Restart this role"))));
    press(g, Key::Enter);  // confirmed
    CHECK(g.snapshot().screen == "scene");
    CHECK(g.snapshot().sceneId == "hall");
    CHECK(g.snapshot().items.empty());
    REQUIRE(chooseAction(g, "Take the lamp"));
    CHECK(g.screenText().find("Saving failed") == std::string::npos);
    Game later(content, card, kMini);
    CHECK(later.snapshot().items == kLamp);
  }
}

TEST_CASE("a Restart whose first write lands but reports failure: the screen and the next start agree") {
  // Review round 5, P5 (PROBE D): the screen said "Your progress is as it
  // was", yet the next start loaded the fresh state. A write that reads back
  // as written counts for a restart.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, Game::Options{"mini", ""});
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));
  saves.fault = {saves.writes + 1, 100000, false, false, false};  // lands, reports failure
  CHECK(g.resetProgress());
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());
  Game later(content, card, kMini);
  CHECK(later.snapshot().items.empty());
}

TEST_CASE("a Restart in play that can't read back the other save says so, and doesn't claim it is unchanged") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, kMini);
  REQUIRE(chooseAction(g, "Take the lamp"));  // slot 0
  saves.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;
  };
  CHECK_FALSE(g.resetProgress());
  g.tick(1000000);
  CHECK(shows(g, "Couldn't start over: mini/slot1/solo.sav can't be read or written. The newest save that could be "
                 "read is unchanged, but what this file holds now is unknown."));
  press(g, Key::Enter);
  CHECK(g.snapshot().items == kLamp);  // play goes on where it was
}

// Closeout review N1: a confirmation on a saves error, and a role chosen on
// the title screen, are for the adventure id and role the screen was shown
// for. If the card changed before the key press (another id, another
// directory sharing the id, the role gone), the old id's saves are neither
// written nor played from: the adventure is loaded again first.
namespace {

std::string renamedMini() { return replaced(kMiniAdventure, "id = \"mini\"", "id = \"renamed\""); }

ReadResult slot1Fails(const std::string& p, const ReadResult& d) {
  return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;
}

}  // namespace

TEST_CASE("Use the save that can still be read, confirmed after the id changed: nothing of the old id's is used") {
  MemoryStorage content = miniContent();
  MemoryStorage card = endingSaved(content);
  const std::map<std::string, std::string> before = card.files;
  FaultyStorage saves(card);
  saves.readFilter = slot1Fails;
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  type(g, "2");  // Use the save that can still be read: the confirmation
  content.files["mini/adventure.toml"] = renamedMini();
  press(g, Key::Enter);
  CHECK(onError(g));
  CHECK(shows(g, "The adventure changed on the card"));
  CHECK(saves.writes == 0);
  CHECK(card.files == before);
  press(g, Key::Enter);  // a retry: the role starts from the new id's saves (none)
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().items.empty());
  REQUIRE(chooseAction(g, "Take the lamp"));
  CHECK(card.files.at(kSlot0) == before.at(kSlot0));
  CHECK(card.files.at(kSlot1) == before.at(kSlot1));
}

TEST_CASE("Restart this role, confirmed after the id changed: the old id's saves are left as they are") {
  MemoryStorage content = miniContent();
  MemoryStorage card = endingSaved(content);
  const std::map<std::string, std::string> before = card.files;
  FaultyStorage saves(card);
  saves.readFilter = slot1Fails;
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  type(g, "3");  // Restart this role: the confirmation
  content.files["mini/adventure.toml"] = renamedMini();
  press(g, Key::Enter);
  CHECK(onError(g));
  CHECK(shows(g, "The adventure changed on the card"));
  CHECK(saves.writes == 0);
  CHECK(card.files == before);
}

TEST_CASE("Restart this role, confirmed after the role left the adventure: nothing is written") {
  MemoryStorage content = miniContent();
  MemoryStorage card = endingSaved(content);
  const std::map<std::string, std::string> before = card.files;
  FaultyStorage saves(card);
  saves.readFilter = slot1Fails;
  Game g(content, saves, kMini);
  REQUIRE(onError(g));
  press(g, Key::Escape);
  SUBCASE("Use the save that can still be read") { type(g, "2"); }
  SUBCASE("Restart this role") { type(g, "3"); }
  content.files["mini/adventure.toml"] = replaced(kMiniAdventure, "id = \"solo\"", "id = \"alone\"");
  press(g, Key::Enter);
  CHECK(onError(g));
  CHECK(shows(g, "The adventure changed on the card"));
  CHECK(saves.writes == 0);
  CHECK(card.files == before);
}

TEST_CASE("a recovery confirmed after another folder took the same id: refused as a duplicate, nothing written") {
  MemoryStorage content;
  addAdventure(content, "mini", "mini", "Mini");
  MemoryStorage card = endingSaved(miniContent());
  const std::map<std::string, std::string> before = card.files;
  FaultyStorage saves(card);
  saves.readFilter = slot1Fails;
  Game g(content, saves, Game::Options{"", "", true});
  type(g, "1");
  type(g, "1");
  REQUIRE(onError(g));
  press(g, Key::Escape);
  SUBCASE("Use the save that can still be read") { type(g, "2"); }
  SUBCASE("Restart this role") { type(g, "3"); }
  addAdventure(content, "copy", "mini", "Mini again");
  press(g, Key::Enter);
  CHECK(onError(g));
  CHECK(shows(g, "is also used by"));
  CHECK(saves.writes == 0);
  CHECK(card.files == before);
}

TEST_CASE("a role chosen on the title after the id changed starts from the new id's saves, not the old one's") {
  MemoryStorage content = miniContent();
  MemoryStorage card = endingSaved(content);  // mini's solo: the ending
  const std::map<std::string, std::string> before = card.files;
  Game g(content, card, Game::Options{"mini", ""});
  REQUIRE(g.snapshot().screen == "title");
  content.files["mini/adventure.toml"] = renamedMini();
  type(g, "1");
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
  CHECK(g.snapshot().items.empty());
  REQUIRE(chooseAction(g, "Take the lamp"));
  CHECK(card.files.at(kSlot0) == before.at(kSlot0));
  CHECK(card.files.at(kSlot1) == before.at(kSlot1));
  CHECK(card.files.count("renamed/slot0/solo.sav") == 1);
}

TEST_CASE("a role chosen on the title after it left the adventure: the title shows the roles as they are now") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  Game g(content, card, Game::Options{"mini", ""});
  REQUIRE(g.snapshot().screen == "title");
  content.files["mini/adventure.toml"] = replaced(kMiniAdventure, "id = \"solo\"", "id = \"alone\"");
  type(g, "1");
  CHECK(g.snapshot().screen == "title");
  CHECK(card.files.empty());
}

// Closeout review N2: a restart that wasn't done may have left the saves
// holding something other than the progress being played. Then the screen
// says saving failed, and leaving asks first, as after any failed save. When
// the newest save is untouched and nothing else can load in its place, the
// progress is as it was, and nothing is said.
TEST_CASE("a Restart that leaves the saves uncertain: saving shows as failed, and leaving asks") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, Game::Options{"mini", ""});
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));  // slot 0
  SUBCASE("the other file can't be read back") { saves.readFilter = slot1Fails; }
  SUBCASE("the saved progress turned unreadable, and the write over it failed") {
    card.files[kSlot0] = "not a save record";
    saves.failAllWrites = true;
  }
  CHECK_FALSE(g.resetProgress());
  g.tick(1000000);
  press(g, Key::Enter);
  CHECK(g.snapshot().items == kLamp);
  CHECK(g.screenText().find("Saving failed") != std::string::npos);
  press(g, Key::Escape);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another role"))));
  CHECK(shows(g, "Leave without it?"));
}

TEST_CASE("a Restart refused with the saves untouched: progress as it was, and leaving doesn't ask") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  detail::PortableState hall;
  hall.scene = "hall";
  card.files[kSlot0] = detail::encodeSaveRecord(5, "mini", "solo", hall);
  card.files[kSlot1] = detail::encodeSaveRecord(4, "mini", "solo", hall);
  FaultyStorage saves(card);
  Game g(content, saves, Game::Options{"mini", ""});
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));  // slot 1, sequence 6; slot 0's older record stays readable
  const std::map<std::string, std::string> before = card.files;
  saves.failAllWrites = true;
  CHECK_FALSE(g.resetProgress());
  g.tick(1000000);
  CHECK(shows(g, "Your progress is as it was."));
  press(g, Key::Enter);
  CHECK(card.files == before);
  CHECK(g.screenText().find("Saving failed") == std::string::npos);
  press(g, Key::Escape);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another role"))));
  CHECK(g.snapshot().screen == "title");
}

TEST_CASE("a Restart that keeps an older save than the one played says saving failed, and leaving asks") {
  // Closeout review, P-A: one failed read made the restart keep slot 0
  // (sequence 5) while slot 1 held the lamp (sequence 6); its write to slot 1
  // then tore. "Your progress is as it was" was false: the next start loads
  // sequence 5, without the lamp. "Kept" must mean the record this game last
  // saved or loaded.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  detail::PortableState hall;
  hall.scene = "hall";
  card.files[kSlot0] = detail::encodeSaveRecord(5, "mini", "solo", hall);
  card.files[kSlot1] = detail::encodeSaveRecord(4, "mini", "solo", hall);
  FaultyStorage saves(card);
  Game g(content, saves, Game::Options{"mini", ""});
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));  // slot 1, sequence 6
  REQUIRE(sequenceIn(card.files[kSlot1]) == 6);
  int slot1Reads = 0;
  saves.readFilter = [&](const std::string& p, const ReadResult& d) {
    return p == kSlot1 && slot1Reads++ == 0 ? statusRead(ReadResult::Status::Failed) : d;
  };
  saves.fault.onWrite = saves.writes + 1;
  saves.fault.keepBytes = 10;  // the write to slot 1 tears
  CHECK_FALSE(g.resetProgress());
  g.tick(1000000);
  CHECK_FALSE(shows(g, "Your progress is as it was."));
  press(g, Key::Enter);
  CHECK(g.snapshot().items == kLamp);
  CHECK(g.screenText().find("Saving failed") != std::string::npos);
  press(g, Key::Escape);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another role"))));
  CHECK(shows(g, "Leave without it?"));
}

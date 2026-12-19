// Persistence through the Game facade (ADR-0004): whatever happens to the
// card, a restart yields the last good state or a fresh start, never a crash.
// The slot-level rules are tested in test_save.cpp; these tests prove the
// game uses them: what it saves, when, and what it resumes.

#include <doctest.h>

#include <cstdio>
#include <string>
#include <vector>

#include "save.hpp"
#include "support.hpp"
#include "tandem/game.hpp"

using namespace tandem;
using namespace tandem::test;

namespace {

struct Step {
  const char* label;
  const char* answer;  // nullptr: not a prompt
};

// The archivist's walkthrough as a player would key it in, wrong answers
// included: five state-changing actions, so five saves.
const std::vector<Step> kArchivist = {
    {"Walk to the stacks", nullptr},
    {"Open the botany book", nullptr},
    {"Return to the reading room", nullptr},
    {"Try the cabinet dials", "1234"},
    {"Try the cabinet dials", "4127"},
    {"Try the drawer's letter wheels", "seeds"},
    {"Try the drawer's letter wheels", "roots"},
};

const Game::Options kOptions{"example", "archivist"};

struct State {
  std::string scene;
  std::vector<std::string> flags;
  std::vector<std::string> items;
  bool operator==(const State& o) const { return scene == o.scene && flags == o.flags && items == o.items; }
};

State stateOf(const Game& g) {
  const GameSnapshot s = g.snapshot();
  return State{s.sceneId, s.flags, s.items};
}

std::string describe(const State& s) {
  std::string out = s.scene + " |";
  for (const auto& f : s.flags) {
    out += " " + f;
  }
  out += " |";
  for (const auto& i : s.items) {
    out += " " + i;
  }
  return out;
}

// Plays the steps; stops early once the storage has lost power.
void play(Game& g, const FaultyStorage* storage) {
  for (const Step& step : kArchivist) {
    if (storage != nullptr && storage->poweredOff) {
      return;
    }
    REQUIRE(chooseAction(g, step.label));
    if (step.answer != nullptr) {
      answerPrompt(g, step.answer);
    }
  }
}

std::string slot(int n) { return "example/slot" + std::to_string(n) + "/archivist.sav"; }

// A clean run: the state after each save, and each save's record.
struct History {
  std::vector<State> afterSave;  // [0] is the fresh state
  std::vector<std::string> records;  // records[n] is save n (1-based; [0] unused)
};

History cleanHistory(MemoryStorage& content) {
  History h;
  MemoryStorage card;
  Game g(content, card, kOptions);
  h.afterSave.push_back(stateOf(g));
  h.records.emplace_back();
  for (const Step& step : kArchivist) {
    const int before = card.writes;
    REQUIRE(chooseAction(g, step.label));
    if (step.answer != nullptr) {
      answerPrompt(g, step.answer);
    }
    REQUIRE(card.writes - before <= 1);
    if (card.writes > before) {
      h.afterSave.push_back(stateOf(g));
      h.records.push_back(card.files[slot((card.writes - 1) % 2)]);
    }
  }
  return h;
}

}  // namespace

TEST_CASE("a clean play saves once per state-changing action") {
  MemoryStorage content = exampleContent();
  const History h = cleanHistory(content);
  // Walk, read, return, open the cabinet, unlock: the wrong answer saves nothing.
  REQUIRE(h.afterSave.size() == 6);
  CHECK(h.afterSave.back().scene == "drawer");
}

TEST_CASE("power lost during any save, at any byte, resumes at the last good state") {
  MemoryStorage content = exampleContent();
  const History h = cleanHistory(content);
  int runs = 0;
  for (std::size_t n = 1; n < h.afterSave.size(); ++n) {
    const std::string& full = h.records[n];
    for (std::size_t keep = 0; keep <= full.size(); ++keep) {
      for (bool overOld : {false, true}) {
        CAPTURE(n);
        CAPTURE(keep);
        CAPTURE(overOld);
        MemoryStorage card;
        {
          FaultyStorage storage(card);
          storage.fault = {static_cast<int>(n), keep, overOld, false, true};
          Game g(content, storage, kOptions);
          play(g, &storage);
          REQUIRE(storage.poweredOff);
        }
        // Power back: a new game on what the card holds.
        Game resumed(content, card, kOptions);
        const bool landed = card.files[slot(static_cast<int>((n - 1) % 2))] == full;
        const State expected = landed ? h.afterSave[n] : h.afterSave[n - 1];
        const State actual = stateOf(resumed);
        const std::string why = describe(actual) + " != " + describe(expected);
        CHECK_MESSAGE(actual == expected, why);
        CHECK(resumed.snapshot().screen != "error");
        ++runs;
      }
    }
  }
  CHECK(runs > 1000);
}

TEST_CASE("failed saves while playing on: a restart has the last good state, the next save recovers") {
  MemoryStorage content = exampleContent();
  const History h = cleanHistory(content);
  for (std::size_t n = 1; n < h.afterSave.size(); ++n) {
    CAPTURE(n);
    MemoryStorage card;
    FaultyStorage storage(card);
    // Save n fails part-way; the rest of the play goes on normally.
    storage.fault = {static_cast<int>(n), h.records[n].size() / 2, false, false, false};
    {
      Game g(content, storage, kOptions);
      play(g, &storage);
      CHECK(stateOf(g) == h.afterSave.back());
      if (n < h.afterSave.size() - 1) {
        // Later saves succeeded, so the card has the final state.
        Game resumed(content, card, kOptions);
        CHECK(stateOf(resumed) == h.afterSave.back());
      } else {
        // The last save failed: the card has the one before.
        CHECK(g.screenText().find("Saving failed") != std::string::npos);
        Game resumed(content, card, kOptions);
        CHECK(stateOf(resumed) == h.afterSave[n - 1]);
      }
    }
  }
}

TEST_CASE("a card that loses every write: the game plays on and a restart starts fresh") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  FaultyStorage storage(card);
  storage.failAllWrites = true;
  Game g(content, storage, kOptions);
  play(g, &storage);
  CHECK(g.snapshot().sceneId == "drawer");
  Game resumed(content, card, kOptions);
  CHECK(resumed.snapshot().sceneId == "reading_room");
  CHECK(resumed.snapshot().screen == "scene");
}

constexpr std::size_t kNothingLoaded = 99;

TEST_CASE("corrupt, truncated, garbage or unreadable slots at start") {
  MemoryStorage content = exampleContent();
  const History h = cleanHistory(content);
  MemoryStorage played;
  {
    Game g(content, played, kOptions);
    play(g, nullptr);
  }
  // Save 5 is in slot 0, save 4 in slot 1.
  const std::string newest = slot(0);
  using Filter = std::function<ReadResult(const std::string&, const ReadResult&)>;
  struct Case {
    const char* name;
    Filter filter;
    std::size_t expectedSave;
    const char* screen;
  };
  const Case cases[] = {
      {"newest truncated",
       [&](const std::string& p, const ReadResult& d) {
         return p == newest && d.ok() ? okRead(d.data.substr(0, d.data.size() - 1)) : d;
       },
       4, "scene"},
      {"newest has a flipped bit",
       [&](const std::string& p, const ReadResult& d) {
         if (p != newest || !d.ok()) {
           return d;
         }
         std::string x = d.data;
         x[40] = static_cast<char>(x[40] ^ 0x04);
         return okRead(x);
       },
       4, "scene"},
      // Review round 4, R1: playing on from save 4 would go back silently,
      // and its next save would overwrite save 5. Nothing loads.
      {"newest unreadable",
       [&](const std::string& p, const ReadResult& d) {
         return p == newest ? statusRead(ReadResult::Status::Failed) : d;
       },
       kNothingLoaded, "error"},
      {"both garbage",
       [&](const std::string&, const ReadResult&) { return okRead(std::string("\x89PNG\r\n\x1a\n", 8)); }, 0,
       "message"},
      {"both missing", [&](const std::string&, const ReadResult&) { return statusRead(ReadResult::Status::Missing); },
       0, "scene"},
  };
  for (const Case& c : cases) {
    CAPTURE(c.name);
    FaultyStorage storage(played);
    storage.readFilter = c.filter;
    Game g(content, storage, kOptions);
    CHECK(stateOf(g) == (c.expectedSave == kNothingLoaded ? State{} : h.afterSave[c.expectedSave]));
    CHECK(g.snapshot().screen == c.screen);
  }
}

TEST_CASE("another role's, another adventure's or a newer format's record is not loaded") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  {
    Game g(content, card, kOptions);
    REQUIRE(chooseAction(g, "Walk to the stacks"));
  }
  const std::string archivistRecord = card.files[slot(0)];

  SUBCASE("copied to the other role's slot") {
    card.files["example/slot0/gardener.sav"] = archivistRecord;
    Game gardener(content, card, Game::Options{"example", "gardener"});
    CHECK(gardener.snapshot().sceneId == "potting_shed");
    CHECK(gardener.snapshot().screen == "message");  // a file existed: say so
  }
  SUBCASE("the adventure was renamed") {
    content.files["example/adventure.toml"] =
        replaced(content.files["example/adventure.toml"], "id = \"example\"", "id = \"renamed\"");
    card.files["renamed/slot0/archivist.sav"] = archivistRecord;
    Game g(content, card, kOptions);
    CHECK(g.snapshot().sceneId == "reading_room");
  }
  SUBCASE("a newer engine's record with a higher sequence") {
    // Not loaded, and not played past either: the older record beside it
    // would go back, and its next save would replace the newer progress.
    // The role waits on the saves error (ADR-0004, amendment of 2026-12-13;
    // before, it played on from the older record).
    detail::PortableState s;
    s.scene = "drawer";
    std::string newer = detail::encodeSaveRecord(99, "example", "archivist", s);
    newer.replace(0, 13, "tandem-save 2");
    const std::string body = newer.substr(0, newer.rfind("crc "));
    char hex[9];
    std::snprintf(hex, sizeof hex, "%08x", static_cast<unsigned>(detail::crc32(body)));
    card.files[slot(1)] = body + "crc " + hex + "\n";
    const auto before = card.files;
    Game g(content, card, kOptions);
    CHECK(g.snapshot().screen == "error");
    CHECK(g.snapshot().sceneId.empty());
    CHECK(g.snapshot().error.find("is from a newer version of the game") != std::string::npos);
    CHECK(card.files == before);
  }
}

TEST_CASE("a save from different content: unknown items dropped, flags kept, a lost scene restarts") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  {
    Game g(content, card, kOptions);
    play(g, nullptr);  // ends in the drawer with the note, cabinet_open, read_botany
  }
  std::string role = content.files["example/archivist.toml"];
  role = replaced(role, "[items.note]", "[items.letter]");
  role = replaced(role, "give = [\"note\"]", "give = [\"letter\"]");
  role = replaced(role, "[scenes.drawer]", "[scenes.desk]");
  role = replaced(role, "goto = \"drawer\"", "goto = \"desk\"");
  role = replaced(role, "show_if = [\"read_botany\"]", "show_if = [\"read_ferns\"]");
  role = replaced(role, "set = [\"read_botany\"]", "set = [\"read_ferns\"]");
  content.files["example/archivist.toml"] = role;
  Game g(content, card, kOptions);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "reading_room");
  CHECK(g.snapshot().items.empty());
  CHECK(g.snapshot().flags == std::vector<std::string>{"cabinet_open", "read_botany"});
  // The kept flag survives the next save too.
  REQUIRE(chooseAction(g, "Walk to the stacks"));
  Game again(content, card, kOptions);
  CHECK(again.snapshot().flags == std::vector<std::string>{"cabinet_open", "read_botany"});
  CHECK(again.snapshot().sceneId == "stacks");
}

// ---- reset and reload (review round 1, T3/T4) --------------------------------

namespace {
State freshArchivist() { return State{"reading_room", {}, {}}; }
}  // namespace

TEST_CASE("a reset that can't be saved is refused: nothing changes, and the screen says so") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  FaultyStorage storage(card);
  Game g(content, storage, kOptions);
  REQUIRE(chooseAction(g, "Walk to the stacks"));
  REQUIRE(chooseAction(g, "Open the botany book"));
  const State before = stateOf(g);
  storage.failAllWrites = true;
  CHECK_FALSE(g.resetProgress());
  CHECK(stateOf(g) == before);
  CHECK(g.snapshot().screen == "message");
  g.tick(1000000);
  CHECK(flatText(g).find("Couldn't start over: example/slot0/archivist.sav can't be read or written. Your progress is "
                         "as it was.") != std::string::npos);
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "stacks");
  Game resumed(content, card, kOptions);
  CHECK(stateOf(resumed) == before);
}

TEST_CASE("a reset whose second write fails has still started over for good") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  FaultyStorage storage(card);
  Game g(content, storage, kOptions);
  REQUIRE(chooseAction(g, "Walk to the stacks"));
  REQUIRE(chooseAction(g, "Open the botany book"));
  storage.fault = {storage.writes + 2, 10, false, false, false};
  CHECK(g.resetProgress());
  CHECK(stateOf(g) == freshArchivist());
  Game resumed(content, card, kOptions);
  CHECK(stateOf(resumed) == freshArchivist());
}

TEST_CASE("a reset after a failed reload resets the saves and forgets the kept progress") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  Game g(content, card, kOptions);
  REQUIRE(chooseAction(g, "Walk to the stacks"));
  REQUIRE(chooseAction(g, "Open the botany book"));
  const std::string good = content.files["example/archivist.toml"];
  content.files["example/archivist.toml"] = "broken = [";
  g.reloadContent();
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.resetProgress());
  CHECK(flatText(g).find("This role will start over once its content loads.") != std::string::npos);
  {
    Game other(content, card, kOptions);  // the card already says so
    CHECK(other.snapshot().screen == "error");
  }
  content.files["example/archivist.toml"] = good;
  g.reloadContent();
  CHECK(g.snapshot().screen == "scene");
  CHECK(stateOf(g) == freshArchivist());
  Game resumed(content, card, kOptions);
  CHECK(stateOf(resumed) == freshArchivist());
}

TEST_CASE("a reset while adventure.toml is broken is refused visibly, and the progress survives") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  Game g(content, card, kOptions);
  REQUIRE(chooseAction(g, "Walk to the stacks"));
  const State before = stateOf(g);
  const std::string good = content.files["example/adventure.toml"];
  content.files["example/adventure.toml"] = "format = 1\nid = [";
  g.reloadContent();
  REQUIRE(g.snapshot().screen == "error");
  CHECK_FALSE(g.resetProgress());
  CHECK(flatText(g).find("Can't start over until adventure.toml loads") != std::string::npos);
  content.files["example/adventure.toml"] = good;
  g.reloadContent();
  CHECK(stateOf(g) == before);
}

TEST_CASE("reload keeps the save bookkeeping, so a flaky read then can't redirect the next save") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  FaultyStorage storage(card);
  Game g(content, storage, kOptions);
  REQUIRE(chooseAction(g, "Walk to the stacks"));  // save 1: slot 0, verified
  const State good = stateOf(g);
  storage.fault = {storage.writes + 1, 10, false, false, false};
  REQUIRE(chooseAction(g, "Open the botany book"));  // save 2 tears in slot 1; play goes on
  // While the content reloads, the card returns garbage for slot 0. Had the
  // slots been re-read, slot 0 would look lost and become the next target.
  storage.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == slot(0) ? okRead("garbage") : d;
  };
  g.reloadContent();
  storage.readFilter = nullptr;
  storage.fault = {storage.writes + 1, 10, false, false, true};
  REQUIRE(chooseAction(g, "Return to the reading room"));  // goes to slot 1, tears, power off
  Game resumed(content, card, kOptions);
  CHECK(stateOf(resumed) == good);
}

TEST_CASE("a changed adventure id loads that id's own saves, and the progress stays under the old id") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  Game g(content, card, kOptions);
  REQUIRE(chooseAction(g, "Walk to the stacks"));  // example/slot0
  const std::string example = card.files[slot(0)];
  detail::PortableState there;
  there.scene = "reading_room";
  there.flags = {"read_botany"};
  card.files["renamed/slot0/archivist.sav"] = detail::encodeSaveRecord(7, "renamed", "archivist", there);
  const std::string adventure = content.files["example/adventure.toml"];
  content.files["example/adventure.toml"] = replaced(adventure, "id = \"example\"", "id = \"renamed\"");
  g.reloadContent();
  // Progress belongs to one adventure id and role: the role resumes from
  // the new id's own save, as if it had just been chosen.
  CHECK(g.snapshot().screen == "scene");
  CHECK(stateOf(g) == State{"reading_room", {"read_botany"}, {}});
  REQUIRE(chooseAction(g, "Walk to the stacks"));
  detail::SaveRecord r;
  REQUIRE(detail::decodeSaveRecord(card.files["renamed/slot1/archivist.sav"], "renamed", "archivist", r));
  CHECK(r.sequence == 8);
  CHECK(r.state.flags == std::vector<std::string>{"read_botany"});
  // The old id's progress is untouched, and comes back with the old id.
  CHECK(card.files[slot(0)] == example);
  CHECK(card.files.count(slot(1)) == 0);
  content.files["example/adventure.toml"] = adventure;
  g.reloadContent();
  CHECK(stateOf(g) == State{"stacks", {}, {}});
}

TEST_CASE("progress that couldn't be saved isn't carried to a changed adventure id, and the player is told") {
  MemoryStorage content = exampleContent();
  MemoryStorage card;
  FaultyStorage storage(card);
  Game g(content, storage, kOptions);
  REQUIRE(chooseAction(g, "Walk to the stacks"));  // saved
  storage.failAllWrites = true;
  REQUIRE(chooseAction(g, "Open the botany book"));  // not saved
  content.files["example/adventure.toml"] =
      replaced(content.files["example/adventure.toml"], "id = \"example\"", "id = \"renamed\"");
  const auto before = card.files;
  g.reloadContent();
  g.tick(1000000);
  CHECK(g.snapshot().screen == "message");
  CHECK(flatText(g).find("Progress that couldn't be saved was dropped: this adventure's id has changed. There are "
                         "no saves under the new id, so the role starts from the beginning.") != std::string::npos);
  press(g, Key::Enter);
  g.tick(1000000);
  CHECK(g.snapshot().screen == "scene");
  CHECK(stateOf(g) == freshArchivist());  // "renamed" has no saves yet
  CHECK(card.files == before);
}

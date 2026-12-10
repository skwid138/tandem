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

// The archivist's walkthrough as a player would key it in, wrong answer
// included: five state-changing actions, so five saves.
const std::vector<Step> kArchivist = {
    {"Walk to the stacks", nullptr},
    {"Open the botany book", nullptr},
    {"Return to the reading room", nullptr},
    {"Try the cabinet dials", "1234"},
    {"Try the cabinet dials", "4127"},
    {"Unlock the desk drawer", nullptr},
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

std::string slot(int n) { return "example/archivist." + std::to_string(n) + ".sav"; }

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
  using Filter = std::function<std::optional<std::string>(const std::string&, const std::optional<std::string>&)>;
  struct Case {
    const char* name;
    Filter filter;
    std::size_t expectedSave;
    const char* screen;
  };
  const Case cases[] = {
      {"newest truncated",
       [&](const std::string& p, const std::optional<std::string>& d) {
         return p == newest && d ? std::optional<std::string>(d->substr(0, d->size() - 1)) : d;
       },
       4, "scene"},
      {"newest has a flipped bit",
       [&](const std::string& p, const std::optional<std::string>& d) {
         if (p != newest || !d) {
           return d;
         }
         std::string x = *d;
         x[40] = static_cast<char>(x[40] ^ 0x04);
         return std::optional<std::string>(x);
       },
       4, "scene"},
      {"newest unreadable",
       [&](const std::string& p, const std::optional<std::string>& d) { return p == newest ? std::nullopt : d; }, 4,
       "scene"},
      {"both garbage",
       [&](const std::string&, const std::optional<std::string>&) {
         return std::optional<std::string>(std::string("\x89PNG\r\n\x1a\n", 8));
       },
       0, "message"},
      {"both missing", [&](const std::string&, const std::optional<std::string>&) { return std::nullopt; }, 0,
       "scene"},
  };
  for (const Case& c : cases) {
    CAPTURE(c.name);
    FaultyStorage storage(played);
    storage.readFilter = c.filter;
    Game g(content, storage, kOptions);
    CHECK(stateOf(g) == h.afterSave[c.expectedSave]);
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
    card.files["example/gardener.0.sav"] = archivistRecord;
    Game gardener(content, card, Game::Options{"example", "gardener"});
    CHECK(gardener.snapshot().sceneId == "potting_shed");
    CHECK(gardener.snapshot().screen == "message");  // a file existed: say so
  }
  SUBCASE("the adventure was renamed") {
    content.files["example/adventure.toml"] =
        replaced(content.files["example/adventure.toml"], "id = \"example\"", "id = \"renamed\"");
    card.files["renamed/archivist.0.sav"] = archivistRecord;
    Game g(content, card, kOptions);
    CHECK(g.snapshot().sceneId == "reading_room");
  }
  SUBCASE("a newer engine's record with a higher sequence") {
    detail::PortableState s;
    s.scene = "drawer";
    std::string newer = detail::encodeSaveRecord(99, "example", "archivist", s);
    newer.replace(0, 13, "tandem-save 2");
    const std::string body = newer.substr(0, newer.rfind("crc "));
    char hex[9];
    std::snprintf(hex, sizeof hex, "%08x", static_cast<unsigned>(detail::crc32(body)));
    card.files[slot(1)] = body + "crc " + hex + "\n";
    Game g(content, card, kOptions);
    CHECK(g.snapshot().sceneId == "stacks");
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
  role = replaced(role, "give = [\"brass_key\", \"note\"]", "give = [\"brass_key\", \"letter\"]");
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

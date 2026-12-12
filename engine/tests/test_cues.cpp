// Cues (tandem/cue.hpp): the ring, the typewriter's pacing, the rule that
// turns one key's visible change into cues, and what the Game queues while
// it is played. docs/research/audio.md has the design.

#include <doctest.h>

#include <memory>
#include <string>
#include <vector>

#include "cues.hpp"
#include "support.hpp"
#include "tandem/cue.hpp"
#include "tandem/game.hpp"

using namespace tandem;
using namespace tandem::test;
using detail::CueQueue;
using detail::cuesForKey;
using detail::KeyMark;
using detail::RevealPacer;

namespace {

std::vector<Cue> drain(Game& g) {
  std::vector<Cue> out;
  Cue buffer[4];
  for (std::size_t n; (n = g.takeCues(buffer, 4)) > 0;) {
    out.insert(out.end(), buffer, buffer + n);
  }
  return out;
}

std::string names(const std::vector<Cue>& cues) {
  std::string out;
  for (const Cue c : cues) {
    out += (out.empty() ? "" : " ") + std::string(cueName(c));
  }
  return out;
}

std::string drained(Game& g) { return names(drain(g)); }

std::vector<Cue> forKey(const KeyMark& before, const KeyMark& after, bool backKey = false, bool queued = false) {
  Cue out[detail::kMaxKeyCues];
  const std::size_t n = cuesForKey(before, after, backKey, queued, out);
  return std::vector<Cue>(out, out + n);
}

struct Play {
  MemoryStorage content;
  MemoryStorage saves;
  std::unique_ptr<Game> game;

  explicit Play(MemoryStorage c, const std::string& role = "solo") : content(std::move(c)) {
    game = std::make_unique<Game>(content, saves, Game::Options{"mini", role});
  }
  Game& g() { return *game; }
  std::string screen() const { return game->snapshot().screen; }
};

// The mini adventure with an action that ends the story after a message.
std::string roleWithMessageEnding() {
  return std::string(kMiniRole) + R"(
[[scenes.hall.actions]]
label = "Leave quietly"
text = "You slip out."
goto = "out"
)";
}

}  // namespace

// ---- names ----------------------------------------------------------------

TEST_CASE("every cue has a stable, distinct lowercase name") {
  const char* expected[] = {"reveal", "keystroke", "move", "select", "back", "accepted", "rejected", "ending", "problem"};
  REQUIRE(sizeof expected / sizeof expected[0] == kCueCount);
  for (std::size_t i = 0; i < kCueCount; ++i) {
    CHECK(std::string(cueName(static_cast<Cue>(i))) == expected[i]);
  }
}

// ---- the ring ---------------------------------------------------------------

TEST_CASE("the cue queue hands cues out oldest first, in pieces") {
  CueQueue q;
  q.push(Cue::Move);
  q.push(Cue::Select);
  q.push(Cue::Back);
  Cue out[2];
  REQUIRE(q.take(out, 2) == 2);
  CHECK(out[0] == Cue::Move);
  CHECK(out[1] == Cue::Select);
  CHECK(q.size() == 1);
  REQUIRE(q.take(out, 2) == 1);
  CHECK(out[0] == Cue::Back);
  CHECK(q.take(out, 2) == 0);
  CHECK(q.take(nullptr, 0) == 0);

  // Never more than asked for: the rest of `out` is left alone.
  q.push(Cue::Move);
  q.push(Cue::Select);
  q.push(Cue::Back);
  Cue wide[4] = {Cue::Problem, Cue::Problem, Cue::Problem, Cue::Problem};
  REQUIRE(q.take(wide, 2) == 2);
  CHECK(wide[2] == Cue::Problem);
  CHECK(q.size() == 1);
}

TEST_CASE("a full queue keeps its first 16 cues and counts the dropped ones") {
  CueQueue q;
  for (std::size_t i = 0; i < CueQueue::kCapacity + 4; ++i) {
    q.push(i < CueQueue::kCapacity ? Cue::Move : Cue::Problem);
  }
  CHECK(q.size() == CueQueue::kCapacity);
  CHECK(q.offered() == CueQueue::kCapacity + 4);
  CHECK(q.dropped() == 4);
  Cue out[CueQueue::kCapacity + 4];
  REQUIRE(q.take(out, CueQueue::kCapacity + 4) == CueQueue::kCapacity);
  for (std::size_t i = 0; i < CueQueue::kCapacity; ++i) {
    CHECK(out[i] == Cue::Move);
  }
}

TEST_CASE("the ring wraps around without losing order") {
  CueQueue q;
  Cue out[CueQueue::kCapacity];
  for (int round = 0; round < 5; ++round) {
    for (std::size_t i = 0; i < 11; ++i) {
      q.push(static_cast<Cue>((static_cast<std::size_t>(round) + i) % kCueCount));
    }
    REQUIRE(q.take(out, CueQueue::kCapacity) == 11);
    for (std::size_t i = 0; i < 11; ++i) {
      CHECK(out[i] == static_cast<Cue>((static_cast<std::size_t>(round) + i) % kCueCount));
    }
  }
  CHECK(q.dropped() == 0);
  // Filled to the brim after wrapping: still exactly 16 kept, in order.
  for (std::size_t i = 0; i < CueQueue::kCapacity + 1; ++i) {
    q.push(static_cast<Cue>(i % kCueCount));
  }
  REQUIRE(q.take(out, CueQueue::kCapacity) == CueQueue::kCapacity);
  for (std::size_t i = 0; i < CueQueue::kCapacity; ++i) {
    CHECK(out[i] == static_cast<Cue>(i % kCueCount));
  }
  CHECK(q.dropped() == 1);
}

// ---- the typewriter's pacing ------------------------------------------------

TEST_CASE("Reveal cues come at most every 50 ms of reveal time") {
  RevealPacer p;
  CHECK(p.due(0));
  CHECK_FALSE(p.due(1));
  CHECK_FALSE(p.due(49));
  CHECK(p.due(50));
  CHECK_FALSE(p.due(99));
  CHECK(p.due(130));  // late: the next one is 50 ms after this one
  CHECK_FALSE(p.due(179));
  CHECK(p.due(180));
  p.restart();
  CHECK(p.due(3));  // a new reveal starts over
}

// ---- one key's cues ---------------------------------------------------------

TEST_CASE("a key that changes nothing visible makes no cue") {
  KeyMark m;
  m.scene = 2;
  CHECK(forKey(m, m).empty());
  CHECK(forKey(m, m, true).empty());
}

TEST_CASE("a new screen is Select, or Back when the key was Back") {
  KeyMark before;
  KeyMark after;
  after.screen = 3;
  CHECK(names(forKey(before, after)) == "select");
  CHECK(names(forKey(before, after, true)) == "back");
  KeyMark confirm;
  confirm.confirming = true;  // the menu's confirmation is a screen too
  CHECK(names(forKey(before, confirm)) == "select");
  CHECK(names(forKey(confirm, before, true)) == "back");
}

TEST_CASE("typing is Keystroke and moving is Move, on the same screen") {
  KeyMark before;
  KeyMark typed;
  typed.inputLength = 1;
  CHECK(names(forKey(before, typed)) == "keystroke");
  CHECK(names(forKey(typed, before)) == "keystroke");
  KeyMark moved;
  moved.selected = 1;
  CHECK(names(forKey(before, moved)) == "move");
  KeyMark scrolled;
  scrolled.scroll = 4;
  CHECK(names(forKey(before, scrolled)) == "move");
  // A new screen outranks what changed on it.
  KeyMark both = moved;
  both.screen = 1;
  both.inputLength = 2;
  CHECK(names(forKey(before, both)) == "select");
  KeyMark typedAndScrolled = typed;
  typedAndScrolled.scroll = 1;
  CHECK(names(forKey(before, typedAndScrolled)) == "keystroke");
}

TEST_CASE("a key that already queued a cue gets no navigation cue") {
  KeyMark before;
  KeyMark after;
  after.screen = 4;
  CHECK(forKey(before, after, false, true).empty());
  after.screen = 0;
  after.selected = 1;
  CHECK(forKey(before, after, false, true).empty());
}

TEST_CASE("an error shown, or a save newly failing, is Problem") {
  KeyMark before;
  KeyMark error;
  error.screen = 7;
  error.errorsShown = 1;
  CHECK(names(forKey(before, error)) == "problem");
  CHECK(forKey(error, error).empty());  // still on it: nothing new
  KeyMark again = error;
  again.errorsShown = 2;  // shown again: a retry failed
  CHECK(names(forKey(error, again)) == "problem");
  KeyMark menu;
  menu.screen = 8;
  menu.errorsShown = 2;
  CHECK(names(forKey(menu, again, true)) == "back");  // back to the error already shown
  KeyMark failed;
  failed.saveFailed = true;
  failed.screen = 2;
  CHECK(names(forKey(before, failed)) == "problem");  // instead of select
  CHECK(names(forKey(before, failed, false, true)) == "problem");
  CHECK(forKey(failed, failed).empty());  // failing again says nothing new
}

TEST_CASE("an ending screen reached by an action is Ending") {
  KeyMark acting;
  acting.screen = 1;
  acting.scene = 0;
  KeyMark ending;
  ending.screen = 2;
  ending.ending = true;
  ending.scene = 5;
  CHECK(names(forKey(acting, ending)) == "ending");
  CHECK(names(forKey(acting, ending, false, true)) == "ending");  // after Accepted

  // The message of an action that moves: the scene changed already.
  KeyMark message;
  message.screen = 3;
  message.scene = 5;
  message.messageMoves = true;
  CHECK(names(forKey(message, ending)) == "ending");

  // Back to an ending that was already reached: from the menu, the
  // inventory or a message that doesn't move.
  KeyMark menu = message;
  menu.messageMoves = false;
  CHECK(names(forKey(menu, ending)) == "select");
  CHECK(names(forKey(ending, ending)) == "");

  // Choosing a role whose story is over shows its ending, but no action
  // reached it now.
  KeyMark title;
  title.scene = -1;
  CHECK(names(forKey(title, ending)) == "select");

  // A save failing on the way: both.
  KeyMark endingFailed = ending;
  endingFailed.saveFailed = true;
  CHECK(names(forKey(acting, endingFailed)) == "problem ending");
}

// ---- what the Game queues ---------------------------------------------------

TEST_CASE("starting a game makes no cue") {
  Play p(miniContent());
  CHECK(drained(p.g()) == "");
  Play title(miniContent(), "");
  CHECK(drained(title.g()) == "");
}

TEST_CASE("navigation: Select, Move and Back, and silence when nothing moves") {
  Play p(miniContent());
  press(p.g(), Key::Enter);  // the actions
  CHECK(drained(p.g()) == "select");
  press(p.g(), Key::Down);
  CHECK(drained(p.g()) == "move");
  press(p.g(), Key::Down);  // already the last action
  CHECK(drained(p.g()) == "");
  press(p.g(), Key::Escape);
  CHECK(drained(p.g()) == "back");
  p.g().handleKey(characterKey('i'));  // the inventory
  CHECK(drained(p.g()) == "select");
  press(p.g(), Key::Escape);
  CHECK(drained(p.g()) == "back");
}

TEST_CASE("an action and its message: Select, then Select to continue") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Take the lamp"));
  CHECK(drained(p.g()) == "select select");  // Enter for the actions, then 1
  REQUIRE(p.screen() == "message");
  press(p.g(), Key::Enter);
  CHECK(drained(p.g()) == "select");
}

TEST_CASE("a prompt: Keystroke per change, Rejected, then Accepted and Ending") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Open the door"));
  CHECK(drained(p.g()) == "select select");
  REQUIRE(p.screen() == "prompt");
  press(p.g(), Key::Enter);  // nothing typed: leaves the prompt, like Escape
  CHECK(drained(p.g()) == "back");
  REQUIRE(p.screen() == "actions");
  press(p.g(), Key::Enter);  // its action is still selected: the prompt again
  CHECK(drained(p.g()) == "select");
  REQUIRE(p.screen() == "prompt");
  type(p.g(), "no");
  press(p.g(), Key::Backspace);
  CHECK(drained(p.g()) == "keystroke keystroke keystroke");
  press(p.g(), Key::Backspace);
  press(p.g(), Key::Backspace);  // empty already
  CHECK(drained(p.g()) == "keystroke");
  type(p.g(), "shut");
  press(p.g(), Key::Enter);
  CHECK(drained(p.g()) == "keystroke keystroke keystroke keystroke rejected");
  REQUIRE(p.screen() == "message");
  press(p.g(), Key::Enter);  // back to the prompt
  CHECK(drained(p.g()) == "select");
  type(p.g(), "open");
  drain(p.g());
  press(p.g(), Key::Enter);
  CHECK(drained(p.g()) == "accepted ending");
  REQUIRE(p.screen() == "ending");
}

TEST_CASE("Escape cancels a prompt with Back") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Open the door"));
  drain(p.g());
  press(p.g(), Key::Escape);
  CHECK(drained(p.g()) == "back");
}

TEST_CASE("an ending behind a message is Ending when it appears") {
  Play p(miniContent(kMiniAdventure, roleWithMessageEnding()));
  REQUIRE(chooseAction(p.g(), "Leave quietly"));
  CHECK(drained(p.g()) == "select select");
  REQUIRE(p.screen() == "message");
  press(p.g(), Key::Enter);
  CHECK(drained(p.g()) == "ending");
  REQUIRE(p.screen() == "ending");

  // The menu and back to the ending: navigation, not another ending.
  press(p.g(), Key::Escape);
  CHECK(drained(p.g()) == "back");
  press(p.g(), Key::Enter);  // Continue
  CHECK(drained(p.g()) == "select");
  REQUIRE(p.screen() == "ending");
}

TEST_CASE("back on an ending after a refused restart: no second Ending") {
  MemoryStorage content = miniContent();
  MemoryStorage backing;
  FaultyStorage saves(backing);
  Game g(content, saves, Game::Options{"mini", "solo"});
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  REQUIRE(g.snapshot().screen == "ending");
  drain(g);
  saves.failAllWrites = true;  // the restart can't be saved
  press(g, Key::Escape);
  press(g, Key::Down);
  press(g, Key::Enter);  // Restart
  press(g, Key::Enter);  // confirmed, refused: a notice
  REQUIRE(g.snapshot().screen == "message");
  // The write that failed leaves its file unknown, so saving shows as failed
  // (closeout review N2): the Problem cue, not a second Select.
  CHECK(drained(g) == "back move select problem");
  press(g, Key::Enter);  // back to the ending
  REQUIRE(g.snapshot().screen == "ending");
  CHECK(drained(g) == "select");
}

TEST_CASE("choosing a role whose story is over shows its ending without an Ending cue") {
  MemoryStorage content = miniContent();
  MemoryStorage saves;
  {
    Game g(content, saves, Game::Options{"mini", "solo"});
    REQUIRE(chooseAction(g, "Open the door"));
    answerPrompt(g, "open");
    REQUIRE(g.snapshot().screen == "ending");
  }
  Game again(content, saves, Game::Options{"mini", ""});
  press(again, Key::Enter);  // the role, from the title screen
  REQUIRE(again.snapshot().screen == "ending");
  CHECK(drained(again) == "select");
}

TEST_CASE("the menu: its confirmation is a screen of its own") {
  Play p(miniContent());
  press(p.g(), Key::Escape);
  CHECK(drained(p.g()) == "back");
  REQUIRE(p.screen() == "menu");
  press(p.g(), Key::Down);
  CHECK(drained(p.g()) == "move");
  press(p.g(), Key::Enter);  // Restart: asks first
  CHECK(drained(p.g()) == "select");
  press(p.g(), Key::Escape);  // keep playing
  CHECK(drained(p.g()) == "back");
  REQUIRE(p.screen() == "menu");
  press(p.g(), Key::Enter);  // Restart again
  press(p.g(), Key::Enter);  // confirmed
  CHECK(drained(p.g()) == "select select");
  CHECK(p.screen() == "scene");
}

TEST_CASE("choosing a role on the title screen") {
  Play p(miniContent(), "");
  press(p.g(), Key::Down);  // the only role
  CHECK(drained(p.g()) == "");
  press(p.g(), Key::Enter);
  CHECK(drained(p.g()) == "select");
  CHECK(p.screen() == "scene");
}

TEST_CASE("a save that fails is Problem, once") {
  MemoryStorage content = miniContent();
  MemoryStorage backing;
  FaultyStorage saves(backing);
  saves.failAllWrites = true;
  Game g(content, saves, Game::Options{"mini", "solo"});
  REQUIRE(chooseAction(g, "Take the lamp"));
  CHECK(drained(g) == "select problem");
  press(g, Key::Enter);
  CHECK(drained(g) == "select");
}

TEST_CASE("a role that fails to load is Problem") {
  MemoryStorage content = miniContent(kMiniAdventure, "this is not toml = = =");
  MemoryStorage saves;
  Game g(content, saves, Game::Options{"mini", ""});
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "error");
  CHECK(drained(g) == "problem");
  press(g, Key::Down);  // the error screen is still
  CHECK(drained(g) == "");
}

TEST_CASE("the typewriter: Reveal at most every 50 ms of reveal time, whatever the tick") {
  const std::string adventure = replaced(kMiniAdventure, "text_speed = 0", "text_speed = 60");
  const std::string role = replaced(kMiniRole, "text = \"A hall.\"", "text = \"A long hall with many doors, and a lamp.\"");
  auto reveals = [&](std::uint32_t step, int ticks) {
    Play p(miniContent(adventure, role));
    int count = 0;
    for (int i = 0; i < ticks; ++i) {
      p.g().tick(step);
      for (const Cue c : drain(p.g())) {
        CHECK(c == Cue::Reveal);
        ++count;
      }
    }
    return count;
  };
  // 60 characters a second: the first character shows at 17 ms, then cues at
  // 67, 117 and 167 ms.
  CHECK(reveals(1, 200) == 4);
  CHECK(reveals(5, 40) == 4);
  CHECK(reveals(200, 1) == 1);
  CHECK(reveals(10, 1) == 0);  // nothing shown yet

  // The key that completes a reveal does nothing else, and makes no cue.
  Play p(miniContent(adventure, role));
  p.g().tick(20);
  CHECK(drained(p.g()) == "reveal");
  press(p.g(), Key::Enter);
  CHECK(drained(p.g()) == "");
  CHECK(p.screen() == "scene");
  p.g().tick(1000);
  CHECK(drained(p.g()) == "");  // all shown already

  // A new reveal starts its own pacing: the message's first character is
  // cued although the scene's reveal had reached 600 ms.
  Play q(miniContent(adventure, role));
  q.g().tick(600);
  CHECK(drained(q.g()) == "reveal");
  press(q.g(), Key::Enter);  // completes the reveal
  press(q.g(), Key::Enter);  // the actions
  q.g().handleKey(characterKey('1'));  // Take the lamp: a message
  CHECK(drained(q.g()) == "select select");
  REQUIRE(q.screen() == "message");
  q.g().tick(20);
  CHECK(drained(q.g()) == "reveal");
}

TEST_CASE("takeCues hands out at most what fits, and keeps the rest") {
  Play p(miniContent());
  press(p.g(), Key::Enter);
  press(p.g(), Key::Down);
  press(p.g(), Key::Up);
  Cue one[1];
  REQUIRE(p.g().takeCues(one, 1) == 1);
  CHECK(one[0] == Cue::Select);
  CHECK(drained(p.g()) == "move move");
  CHECK(p.g().takeCues(nullptr, 0) == 0);
}

TEST_CASE("an undrained game keeps its first 16 cues") {
  Play p(miniContent());
  press(p.g(), Key::Enter);
  for (int i = 0; i < 30; ++i) {
    press(p.g(), i % 2 == 0 ? Key::Down : Key::Up);
  }
  const std::vector<Cue> cues = drain(p.g());
  REQUIRE(cues.size() == 16);
  CHECK(cues.front() == Cue::Select);
  CHECK(cues.back() == Cue::Move);
}

// ---- the error screen's retry and restart (docs/architecture.md) ------------

TEST_CASE("the error screen: a failed retry is Problem, a successful one Select") {
  MemoryStorage backing = miniContent();
  RemovableStorage card(backing);
  card.pull();
  MemoryStorage saves;
  Game g(card, saves, Game::Options{"mini", "solo"});
  REQUIRE(g.snapshot().screen == "error");
  CHECK(drained(g) == "");  // starting on an error is silent, like any start
  press(g, Key::Enter);     // the card is still out
  CHECK(drained(g) == "problem");
  press(g, Key::Enter);  // and again: each failed attempt says so
  CHECK(drained(g) == "problem");
  press(g, Key::Down);  // nothing to scroll
  CHECK(drained(g) == "");
  card.insert();
  press(g, Key::Enter);
  REQUIRE(g.snapshot().screen == "scene");
  CHECK(drained(g) == "select");
}

TEST_CASE("unreadable saves: the menu and back are navigation; a confirmed restart is Select") {
  const std::string slot0 = "mini/slot0/solo.sav";
  MemoryStorage content = miniContent();
  MemoryStorage card;
  {
    Game first(content, card, Game::Options{"mini", "solo"});
    REQUIRE(chooseAction(first, "Take the lamp"));
  }
  const std::string bad = card.files[slot0];
  FaultyStorage saves(card);
  saves.readFilter = [&card, slot0, bad](const std::string& path, const ReadResult& data) {
    const auto it = card.files.find(path);
    return path == slot0 && it != card.files.end() && it->second == bad ? statusRead(ReadResult::Status::Failed)
                                                                        : data;
  };
  Game g(content, saves, Game::Options{"mini", "solo"});
  REQUIRE(g.snapshot().screen == "error");
  press(g, Key::Enter);  // a retry still can't read it
  CHECK(drained(g) == "problem");
  press(g, Key::Escape);  // the menu
  CHECK(drained(g) == "back");
  press(g, Key::Escape);  // back to the error as it was: not a new problem
  CHECK(drained(g) == "back");
  REQUIRE(g.snapshot().screen == "error");
  press(g, Key::Escape);
  press(g, Key::Enter);  // Continue: the error again, still not a new problem
  CHECK(drained(g) == "back select");
  press(g, Key::Escape);
  press(g, Key::Down);
  press(g, Key::Enter);  // Restart this role: asks first
  CHECK(drained(g) == "back move select");
  press(g, Key::Enter);  // confirmed: the role starts over
  REQUIRE(g.snapshot().screen == "scene");
  CHECK(drained(g) == "select");
}

TEST_CASE("a restart out of unreadable saves that can't be written either is Problem") {
  const std::string slot0 = "mini/slot0/solo.sav";
  MemoryStorage content = miniContent();
  MemoryStorage card;
  {
    Game first(content, card, Game::Options{"mini", "solo"});
    REQUIRE(chooseAction(first, "Take the lamp"));
  }
  FaultyStorage saves(card);
  saves.readFilter = [slot0](const std::string& path, const ReadResult& data) {
    return path == slot0 ? statusRead(ReadResult::Status::Failed) : data;
  };
  saves.failAllWrites = true;
  Game g(content, saves, Game::Options{"mini", "solo"});
  REQUIRE(g.snapshot().screen == "error");
  press(g, Key::Escape);
  type(g, "2");
  drain(g);
  press(g, Key::Enter);  // confirmed, but the saves can't take it
  REQUIRE(g.snapshot().screen == "error");
  CHECK(drained(g) == "problem");
}

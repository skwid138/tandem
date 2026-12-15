// Saves this engine can't read but that may hold real progress are kept
// (ADR-0004, amendment of 2026-12-13): a record of a later save format, and
// a file over kMaxSaveRecordBytes. Before, both counted as holding nothing:
// with an older record in the other slot, this engine played on from it (a
// silent step back) and its next save wrote over the newer progress. Now the
// role stays on the saves error, nothing is written, the error says a newer
// version of the game may be needed, and only a confirmed Restart this role
// replaces them. Every refused path is checked for writes and for the bytes.

#include <doctest.h>

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "save.hpp"
#include "support.hpp"
#include "tandem/game.hpp"

using namespace tandem;
using namespace tandem::test;
using detail::encodeSaveRecord;
using detail::isLaterSaveFormat;
using detail::kMaxSaveRecordBytes;
using detail::PortableState;
using detail::SaveSlots;

namespace {

const std::string kSlot0 = "mini/slot0/solo.sav";
const std::string kSlot1 = "mini/slot1/solo.sav";
const Game::Options kMini{"mini", "solo"};

PortableState at(const std::string& scene, std::vector<std::string> items = {}) {
  PortableState s;
  s.scene = scene;
  s.items = std::move(items);
  return s;
}

std::string reseal(const std::string& body) {
  char hex[9];
  std::snprintf(hex, sizeof hex, "%08x", static_cast<unsigned>(detail::crc32(body)));
  return body + "crc " + hex + "\n";
}

// A plausible record of a later format: format 1's lines under a new header,
// with a valid CRC, so nothing but the version tells it apart.
std::string laterRecord(std::uint64_t sequence, const PortableState& state, const std::string& version = "2",
                        const std::string& role = "solo") {
  const std::string v1 = encodeSaveRecord(sequence, "mini", role, state);
  const std::string body = v1.substr(0, v1.rfind("crc "));
  return reseal("tandem-save " + version + "\n" + body.substr(std::string("tandem-save 1\n").size()));
}

// What a later format's file might be: its body is anyone's guess.
const std::string kLaterUnknownBody = "tandem-save 3\nsomething this engine has never seen\n";
const std::string kOversized = "tandem-save 2\n" + std::string(kMaxSaveRecordBytes, 'x') + "\n";

bool shows(const Game& g, const std::string& text) { return flatText(g).find(text) != std::string::npos; }

std::uint64_t sequenceIn(const std::string& record) {
  detail::SaveRecord r;
  return detail::decodeSaveRecord(record, "mini", "solo", r) ? r.sequence : 0;
}

struct Arrangement {
  const char* name;
  bool kept0, kept1;   // which slots hold the file to keep
  bool valid0, valid1;  // which hold this engine's own record instead
};
const Arrangement kArrangements[] = {
    {"alone in slot 0", true, false, false, false},
    {"alone in slot 1", false, true, false, false},
    {"in slot 0, an older record in slot 1", true, false, false, true},
    {"in slot 1, an older record in slot 0", false, true, true, false},
    {"in both slots", true, true, false, false},
};

MemoryStorage arranged(const Arrangement& a, const std::string& kept) {
  MemoryStorage card;
  const std::string older = encodeSaveRecord(7, "mini", "solo", at("hall", {"lamp"}));
  if (a.kept0 || a.valid0) {
    card.files[kSlot0] = a.kept0 ? kept : older;
  }
  if (a.kept1 || a.valid1) {
    card.files[kSlot1] = a.kept1 ? kept : older;
  }
  return card;
}

}  // namespace

TEST_CASE("isLaterSaveFormat: the first line \"tandem-save N\", N a decimal other than 1, no leading zero") {
  for (const char* yes : {"tandem-save 2\n", "tandem-save 10\nanything", "tandem-save 9\n\n",
                          "tandem-save 18446744073709551616000\n"}) {  // no number to overflow
    CAPTURE(yes);
    CHECK(isLaterSaveFormat(yes));
  }
  // Torn within the first line (no version's record), this format, and
  // what no version writes: still nothing to keep.
  for (const char* no : {"", "t", "tandem-save", "tandem-save ", "tandem-save 2", "tandem-save 1\n", "tandem-save 1",
                         "tandem-save 02\n", "tandem-save 0\n", "tandem-save \n", "tandem-save\n", "tandem-save 2 \n",
                         "tandem-save  2\n", "tandem-save 2\r\n", "tandem-save +2\n", "tandem-save -2\n",
                         "tandem-save 2.0\n", "tandem-save x\n", "Tandem-save 2\n", "tandem-sav 2\n", "\ntandem-save 2\n"}) {
    CAPTURE(no);
    CHECK_FALSE(isLaterSaveFormat(no));
  }
  CHECK(isLaterSaveFormat(laterRecord(3, at("hall"))));
  CHECK_FALSE(isLaterSaveFormat(encodeSaveRecord(3, "mini", "solo", at("hall"))));
}

TEST_CASE("a record of a later save format is kept, alone or beside an older record, in either slot") {
  const std::string forms[] = {laterRecord(99, at("out")), laterRecord(1, at("hall"), "10"), kLaterUnknownBody,
                               "tandem-save 2\n",
                               // A later format's identity can't be read either: kept too.
                               laterRecord(99, at("out"), "2", "someone_else")};
  for (const std::string& later : forms) {
    for (const Arrangement& a : kArrangements) {
      CAPTURE(later.substr(0, 20));
      CAPTURE(a.name);
      MemoryStorage card = arranged(a, later);
      const auto before = card.files;
      SaveSlots slots(card);
      PortableState loaded;
      CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
      CHECK(slots.problem() == SaveSlots::Problem::LaterFormat);
      CHECK(slots.unreadablePath() == (a.kept0 ? kSlot0 : kSlot1));
      CHECK_FALSE(slots.hasReadableRecord());  // nothing older is offered in its place
      CHECK_FALSE(slots.isFor("mini", "solo"));
      CHECK_FALSE(slots.save(at("out")));
      CHECK(slots.lastFailure() == SaveSlots::Failure::Closed);
      CHECK(card.files == before);
      CHECK(card.writes == 0);
      // A retry finds it as it was.
      CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
      CHECK(card.files == before);
    }
  }
}

TEST_CASE("an oversized file is kept as possibly a later version's record, and isn't read") {
  for (const Arrangement& a : kArrangements) {
    CAPTURE(a.name);
    MemoryStorage card = arranged(a, kOversized);
    const auto before = card.files;
    SaveSlots slots(card);
    PortableState loaded;
    CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    CHECK(slots.problem() == SaveSlots::Problem::TooLarge);
    CHECK(slots.unreadablePath() == (a.kept0 ? kSlot0 : kSlot1));
    CHECK(card.lastMaxBytes == kMaxSaveRecordBytes);  // never asked for more than a record
    CHECK_FALSE(slots.hasReadableRecord());
    CHECK_FALSE(slots.save(at("out")));
    CHECK(card.files == before);
    CHECK(card.writes == 0);
  }
}

TEST_CASE("what no version of the format writes still holds nothing to keep") {
  // Each beside a valid record: that record loads, and the next save writes
  // over the file, as before. Alone, the role starts fresh (Unreadable).
  const std::string v1 = encodeSaveRecord(9, "mini", "solo", at("out"));
  struct Junk {
    const char* name;  // captured instead of the bytes, which needn't be printable
    std::string bytes;
  };
  const Junk junk[] = {
      {"torn", v1.substr(0, v1.size() / 2)},
      {"corrupt: the CRC fails", std::string(v1).replace(30, 1, "Z")},
      {"an empty file", ""},
      {"garbage", std::string(300, '\xA5')},
      {"torn within its first line", "tandem-save 2"},
      {"a leading zero", "tandem-save 02\nseq 9\n"},
      {"a dot", "tandem-save 2.0\n"},
      {"a trailing space", "tandem-save 2 \n"},
      {"a letter", "tandem-save x\n"},
      {"a carriage return", "tandem-save 2\r\n"},
      {"this format, another role's", encodeSaveRecord(99, "mini", "other", at("out"))},
  };
  for (const Junk& entry : junk) {
    CAPTURE(entry.name);
    const std::string& j = entry.bytes;
    MemoryStorage card;
    card.files[kSlot0] = j;
    card.files[kSlot1] = encodeSaveRecord(7, "mini", "solo", at("hall", {"lamp"}));
    SaveSlots slots(card);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    CHECK(loaded.items == std::vector<std::string>{"lamp"});
    CHECK(slots.problem() == SaveSlots::Problem::None);
    CHECK(slots.save(at("out")));  // over the junk in slot 0
    CHECK(sequenceIn(card.files[kSlot0]) == 8);

    MemoryStorage alone;
    alone.files[kSlot0] = j;
    SaveSlots fresh(alone);
    CHECK(fresh.open("mini", "solo", loaded) == SaveSlots::Found::Unreadable);
  }
}

TEST_CASE("a later record or an oversized file that appears after the slots opened is never saved over") {
  for (const std::string& kept : {laterRecord(99, at("out")), kOversized, kLaterUnknownBody}) {
    CAPTURE(kept.substr(0, 16));
    MemoryStorage card;
    {
      SaveSlots first(card);
      PortableState ignored;
      first.open("mini", "solo", ignored);
      REQUIRE(first.save(at("hall")));                // slot 0, sequence 1
      REQUIRE(first.save(at("hall", {"lamp"})));      // slot 1, sequence 2: the next save goes to slot 0
    }
    SaveSlots slots(card);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    // Another device, a newer game, writes slot 0 (the one this save replaces).
    card.files[kSlot0] = kept;
    const auto before = card.files;
    const int writes = card.writes;
    CHECK_FALSE(slots.save(at("out")));
    CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
    CHECK_FALSE(slots.save(at("out")));  // and again: a retry is refused the same way
    CHECK(card.files == before);
    CHECK(card.writes == writes);
    // The next start (a power cycle) holds the role, as for a file found at open.
    SaveSlots next(card);
    CHECK(next.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    CHECK(card.files == before);
  }
}

TEST_CASE("consent to replace a slot that couldn't be read doesn't stretch to a later record found at the open") {
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall", {"lamp"}));
  card.files[kSlot1] = encodeSaveRecord(2, "mini", "solo", at("out"));
  bool fails = true;
  FaultyStorage storage(card);
  storage.readFilter = [&fails](const std::string& p, const ReadResult& d) {
    return p == kSlot1 && fails ? statusRead(ReadResult::Status::Failed) : d;
  };
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  REQUIRE(slots.problem() == SaveSlots::Problem::ReadFailed);
  REQUIRE(slots.hasReadableRecord());
  const SaveSlots::Consent agreed = slots.consent();

  SUBCASE("the slot that couldn't be read now reads, and holds a later format's record") {
    fails = false;
    card.files[kSlot1] = laterRecord(3, at("out"));
    const auto before = card.files;
    CHECK(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Unavailable);
    CHECK(slots.problem() == SaveSlots::Problem::LaterFormat);
    CHECK_FALSE(slots.hasReadableRecord());
    CHECK_FALSE(slots.save(at("hall")));
    CHECK(card.files == before);
    CHECK(storage.writes == 0);
  }
  SUBCASE("the readable record it named is now a later format's") {
    card.files[kSlot0] = laterRecord(3, at("out"));
    const auto before = card.files;
    CHECK(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Unavailable);
    CHECK(slots.problem() == SaveSlots::Problem::LaterFormat);
    CHECK(slots.unreadablePath() == kSlot0);
    CHECK_FALSE(slots.save(at("hall")));
    CHECK(card.files == before);
    CHECK(storage.writes == 0);
  }
  SUBCASE("given and applied, it covers the named slot whatever it turns out to hold (as its confirmation said)") {
    // The limit of the protection: the player agreed to replace that file,
    // "and any progress it holds" with it, without anyone knowing what it held.
    REQUIRE(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Record);
    fails = false;
    card.files[kSlot1] = laterRecord(3, at("out"));
    CHECK(slots.save(at("out")));
    CHECK(sequenceIn(card.files[kSlot1]) == 2);
  }
}

TEST_CASE("a read that fails beside a later record: nothing is offered, and nothing is written") {
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall"));
  card.files[kSlot1] = laterRecord(2, at("out"));
  const auto before = card.files;
  FaultyStorage storage(card);
  storage.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot0 ? statusRead(ReadResult::Status::Failed) : d;
  };
  SaveSlots slots(storage);
  PortableState loaded;
  CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  // The kept file is named, though slot 0's read failed first: it is what a
  // restart would destroy, and what a newer version of the game would read
  // (review B1-1). A retry of the read alone wouldn't help.
  CHECK(slots.problem() == SaveSlots::Problem::LaterFormat);
  CHECK(slots.unreadablePath() == kSlot1);
  CHECK_FALSE(slots.hasReadableRecord());
  CHECK_FALSE(slots.save(at("hall")));
  CHECK(card.files == before);
  CHECK(storage.writes == 0);
}

TEST_CASE("a confirmed restart replaces a kept file: the player's deliberate way out") {
  for (const std::string& kept : {laterRecord(99, at("out")), kOversized}) {
    MemoryStorage card;
    card.files[kSlot0] = encodeSaveRecord(7, "mini", "solo", at("hall", {"lamp"}));
    card.files[kSlot1] = kept;
    SaveSlots slots(card);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    REQUIRE(slots.restart(at("hall")).done);
    CHECK(slots.problem() == SaveSlots::Problem::None);
    CHECK_FALSE(isLaterSaveFormat(card.files[kSlot1]));
    SaveSlots again(card);
    CHECK(again.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    CHECK(loaded.scene == "hall");
    CHECK(loaded.items.empty());
  }
}

TEST_CASE("the game: a save from a newer version holds the role, says why, and offers no older save") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall", {"lamp"}));
  card.files[kSlot1] = laterRecord(2, at("out"));
  const auto before = card.files;
  Game g(content, card, kMini);
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error ==
        "Save file mini/slot1/solo.sav is from a newer version of the game, which may be needed to play on from it. "
        "Your saved progress is left untouched.");
  press(g, Key::Enter);  // a retry finds it as it was
  CHECK(g.snapshot().screen == "error");
  press(g, Key::Escape);
  CHECK(g.screenText().rfind("Menu\n1. Back\n2. Restart this role\n\n", 0) == 0);
  type(g, "2");
  CHECK(shows(g, "Start this role over from the beginning? All of its progress will be lost. That includes the "
                 "save file this version of the game can't read, which may hold newer progress."));
  press(g, Key::Escape);  // not confirmed
  press(g, Key::Escape);
  CHECK(g.snapshot().screen == "error");
  CHECK(card.files == before);
  CHECK(card.writes == 0);

  // Confirmed: the deliberate way out.
  press(g, Key::Escape);
  type(g, "2");
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
  CHECK(g.snapshot().items.empty());
  Game later(content, card, kMini);
  CHECK(later.snapshot().sceneId == "hall");
  CHECK(later.snapshot().items.empty());
}

TEST_CASE("the game: an oversized save file may be from a newer version, and is left as it is") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  card.files[kSlot0] = kOversized;
  const auto before = card.files;
  Game g(content, card, kMini);
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error ==
        "Save file mini/slot0/solo.sav is too large for this version of the game. It may be from a newer version, "
        "which may be needed to play on from it. Your saved progress is left untouched.");
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "error");
  CHECK(card.files == before);
  CHECK(card.writes == 0);
}

TEST_CASE("the game: a newer version's save put on the card mid-game is never saved over; leaving says why") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  Game g(content, card, Game::Options{"mini", ""});
  type(g, "1");
  REQUIRE(chooseAction(g, "Take the lamp"));  // slot 0, sequence 1: the next save goes to slot 1
  card.files[kSlot1] = laterRecord(5, at("out"));
  const auto before = card.files;
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  REQUIRE(g.snapshot().screen == "ending");
  CHECK(card.files == before);
  press(g, Key::Escape);
  REQUIRE(menuNumber(g, "Choose another role") > 0);
  g.handleKey(characterKey(static_cast<char>('0' + menuNumber(g, "Choose another role"))));
  CHECK(shows(g, "Your latest progress isn't saved: this role's save files are no longer the ones this game "
                 "loaded or saved."));
  CHECK(card.files == before);
}

TEST_CASE("the game: a read that fails beside a newer version's file still warns before a restart") {
  // Review B1-1: the error and the confirmation named only slot 0's failed
  // read, and the confirmed restart then wrote over slot 1's newer record.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall"));
  card.files[kSlot1] = laterRecord(2, at("out"));
  FaultyStorage saves(card);
  saves.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot0 ? statusRead(ReadResult::Status::Failed) : d;
  };
  Game g(content, saves, kMini);
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.snapshot().error.rfind("Save file mini/slot1/solo.sav is from a newer version of the game", 0) == 0);
  press(g, Key::Escape);
  type(g, "2");  // Restart this role
  CHECK(shows(g, "That includes the save file this version of the game can't read"));
  CHECK(saves.writes == 0);
}

TEST_CASE("the game: a restart confirmed before a remount revealed a newer version's file writes nothing") {
  // Review B1-2: a card put back leaves a stale mount, so both reads fail and
  // the confirmation can't know what the slots hold. The restart's own
  // remount then reads a later format's record in slot 1. The player never
  // agreed to lose that: nothing is written, and the error says what is there.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall"));
  card.files[kSlot1] = laterRecord(2, at("out"));
  const auto before = card.files;
  RemovableStorage saves(card);
  saves.pull();
  saves.insert();  // back in, but the mount is stale until a refresh
  Game g(content, saves, kMini);
  REQUIRE(g.snapshot().screen == "error");
  REQUIRE(g.snapshot().error.rfind("Save file mini/slot0/solo.sav can't be read", 0) == 0);
  press(g, Key::Escape);
  type(g, "2");
  REQUIRE(shows(g, "Start this role over from the beginning?"));
  CHECK_FALSE(shows(g, "can't read, which may hold newer progress"));  // nothing to warn of, as far as it knew
  press(g, Key::Enter);  // confirmed: the remount shows slot 1 for what it is
  CHECK(g.snapshot().screen == "error");
  CHECK(g.snapshot().error.rfind("Save file mini/slot1/solo.sav is from a newer version of the game", 0) == 0);
  CHECK(shows(g, "Nothing was done"));
  CHECK(card.files == before);
  // Asked again, with the warning, the restart goes ahead.
  press(g, Key::Escape);
  type(g, "2");
  REQUIRE(shows(g, "That includes the save file this version of the game can't read"));
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
  CHECK_FALSE(isLaterSaveFormat(card.files[kSlot1]));
}

TEST_CASE("a restart isn't done while a newer version's file is still there after a write that didn't land") {
  // Review B1-3: a write that reports success but leaves the file as it was
  // counted as clearing it, because a later format's record decodes as no
  // record. The restart reported done, and the next open held the role again.
  MemoryStorage card;
  card.files[kSlot0] = laterRecord(4, at("out"));
  card.files[kSlot1] = laterRecord(5, at("out"));
  FaultyStorage storage(card);
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  storage.fault = {storage.writes + 1, 0, true, true, false};  // reports success; the old bytes stay
  const SaveSlots::Restarted r = slots.restart(at("hall"));
  CHECK_FALSE(r.done);
  CHECK(slots.unreadablePath() == kSlot0);
  SaveSlots again(card);
  CHECK(again.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
}

TEST_CASE("a kept file beside a torn or corrupt record of this format, or a failed read, holds the role") {
  const std::string v1 = encodeSaveRecord(9, "mini", "solo", at("out"));
  const std::string torn = v1.substr(0, v1.size() / 2);
  const std::string corrupt = std::string(v1).replace(30, 1, "Z");
  for (const std::string& damaged : {torn, corrupt}) {
    for (int keptSlot = 0; keptSlot < 2; ++keptSlot) {
      CAPTURE(keptSlot);
      MemoryStorage card;
      card.files[keptSlot == 0 ? kSlot0 : kSlot1] = laterRecord(3, at("out"));
      card.files[keptSlot == 0 ? kSlot1 : kSlot0] = damaged;
      const auto before = card.files;
      SaveSlots slots(card);
      PortableState loaded;
      CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
      CHECK(slots.problem() == SaveSlots::Problem::LaterFormat);
      CHECK(slots.unreadablePath() == (keptSlot == 0 ? kSlot0 : kSlot1));
      CHECK_FALSE(slots.save(at("hall")));
      CHECK(card.files == before);
    }
  }
  // A kept file in slot 0, slot 1's read failing.
  MemoryStorage card;
  card.files[kSlot0] = laterRecord(3, at("out"));
  card.files[kSlot1] = encodeSaveRecord(2, "mini", "solo", at("hall"));
  FaultyStorage storage(card);
  storage.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;
  };
  SaveSlots slots(storage);
  PortableState loaded;
  CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  CHECK(slots.problem() == SaveSlots::Problem::LaterFormat);
  CHECK(slots.unreadablePath() == kSlot0);
  CHECK_FALSE(slots.hasReadableRecord());
  CHECK(storage.writes == 0);
}

TEST_CASE("problem() describes the last open() only") {
  MemoryStorage card;
  card.files[kSlot0] = laterRecord(3, at("out"));
  SaveSlots slots(card);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  REQUIRE(slots.problem() == SaveSlots::Problem::LaterFormat);
  card.files[kSlot0] = encodeSaveRecord(3, "mini", "solo", at("out"));  // the player put an older card in
  CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
  CHECK(slots.problem() == SaveSlots::Problem::None);
  CHECK(slots.unreadablePath().empty());
}

TEST_CASE("a restart refused beside a kept file leaves it, and no longer claims to know what it is") {
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(7, "mini", "solo", at("hall", {"lamp"}));
  card.files[kSlot1] = laterRecord(9, at("out"));
  const auto before = card.files;
  FaultyStorage storage(card);
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  storage.fault = {storage.writes + 1, 0, true, false, false};  // the first write (slot 1) refused: nothing lands
  const SaveSlots::Restarted r = slots.restart(at("hall"));
  CHECK_FALSE(r.done);
  CHECK(r.kept);
  CHECK(card.files == before);
  CHECK(slots.problem() == SaveSlots::Problem::None);  // a fresh open says what is there
  CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  CHECK(slots.problem() == SaveSlots::Problem::LaterFormat);
}

TEST_CASE("the game: the restart's confirmation warns of an oversized file, and only of a kept one") {
  MemoryStorage content = miniContent();
  {
    MemoryStorage card;
    card.files[kSlot0] = kOversized;
    Game g(content, card, kMini);
    REQUIRE(g.snapshot().screen == "error");
    press(g, Key::Escape);
    type(g, "2");
    CHECK(shows(g, "That includes the save file this version of the game can't read"));
  }
  {
    // A plain read failure: the confirmation as it always was.
    MemoryStorage card;
    card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall"));
    FaultyStorage saves(card);
    saves.readFilter = [](const std::string&, const ReadResult&) { return statusRead(ReadResult::Status::Failed); };
    Game g(content, saves, kMini);
    REQUIRE(g.snapshot().screen == "error");
    press(g, Key::Escape);
    type(g, "2");
    CHECK(shows(g, "Start this role over from the beginning? All of its progress will be lost."));
    CHECK_FALSE(shows(g, "That includes"));
  }
}

TEST_CASE("the game: after a restart that failed beside a kept file, the next one is asked about it again") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall", {"lamp"}));
  card.files[kSlot1] = laterRecord(2, at("out"));
  const auto before = card.files;
  FaultyStorage saves(card);
  Game g(content, saves, kMini);
  REQUIRE(g.snapshot().screen == "error");
  press(g, Key::Escape);
  type(g, "2");
  REQUIRE(shows(g, "That includes the save file this version of the game can't read"));
  saves.fault = {saves.writes + 1, 0, true, false, false};  // its first write is refused: nothing lands
  press(g, Key::Enter);
  REQUIRE(g.snapshot().screen == "error");
  CHECK(card.files == before);
  // Asked again without the warning (the failed restart no longer vouches
  // for what the slots hold), it finds the kept file and does nothing...
  press(g, Key::Escape);
  type(g, "2");
  CHECK_FALSE(shows(g, "That includes"));
  press(g, Key::Enter);
  CHECK(g.snapshot().error.rfind("Save file mini/slot1/solo.sav is from a newer version of the game", 0) == 0);
  CHECK(shows(g, "Nothing was done"));
  CHECK(card.files == before);
  // ...and asked with the warning, it goes ahead.
  press(g, Key::Escape);
  type(g, "2");
  REQUIRE(shows(g, "That includes the save file this version of the game can't read"));
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK_FALSE(isLaterSaveFormat(card.files[kSlot1]));
}

TEST_CASE("the platform's own reset is its consent: it replaces a kept file the menu's Restart warns of") {
  // Game::resetProgress is a platform's call (the simulator's developer
  // reset key), documented as replacing whatever the role's slots hold. The
  // menu's Restart asks first and warns of the kept file (tests above); this
  // pins the other side of that boundary, so changing it is deliberate.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall", {"lamp"}));
  card.files[kSlot1] = laterRecord(2, at("out"));
  Game g(content, card, kMini);
  REQUIRE(g.snapshot().screen == "error");
  CHECK(g.resetProgress());
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "hall");
  CHECK(g.snapshot().items.empty());
  CHECK_FALSE(isLaterSaveFormat(card.files[kSlot0]));
  CHECK_FALSE(isLaterSaveFormat(card.files[kSlot1]));
  Game later(content, card, kMini);
  CHECK(later.snapshot().screen == "scene");
  CHECK(later.snapshot().items.empty());
}

TEST_CASE("the game: after a failed restart from the saves error, a newer version's file put on the card since is kept") {
  // The first restart's remount reads both slots, and its writes fail; the
  // error says to check the card on a computer. A newer version saves on it
  // meanwhile. The next Restart's confirmation can't know (it is built from
  // what the slots held before), so the restart must read the slots again
  // after its remount, find the file and write nothing; one warned of it then
  // replaces it. Both kinds of kept file.
  for (const bool oversized : {false, true}) {
    CAPTURE(oversized);
    MemoryStorage content = miniContent();
    MemoryStorage card;
    card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall", {"lamp"}));
    card.files[kSlot1] = encodeSaveRecord(2, "mini", "solo", at("out"));
    RemovableStorage saves(card);
    saves.pull();
    saves.insert();  // a stale mount: nothing reads until the remount
    Game g(content, saves, kMini);
    REQUIRE(g.snapshot().screen == "error");
    saves.refuseWrites = true;
    press(g, Key::Escape);
    type(g, "2");
    press(g, Key::Enter);  // the remount reads both slots; the writes fail
    REQUIRE(g.snapshot().screen == "error");
    REQUIRE(shows(g, "Check it on a computer"));

    saves.pull();
    saves.refuseWrites = false;
    card.files[kSlot1] = oversized ? kOversized : laterRecord(3, at("out", {"lamp"}));
    saves.insert();
    const auto before = card.files;
    press(g, Key::Escape);
    type(g, "2");
    REQUIRE_FALSE(shows(g, "That includes"));  // built before the remount
    press(g, Key::Enter);
    CHECK(g.snapshot().screen == "error");
    CHECK(shows(g, "Nothing was done"));
    CHECK(card.files == before);

    press(g, Key::Escape);
    type(g, "2");
    REQUIRE(shows(g, "That includes the save file this version of the game can't read"));
    press(g, Key::Enter);
    CHECK(g.snapshot().screen == "scene");
    CHECK_FALSE(isLaterSaveFormat(card.files[kSlot1]));
    CHECK(card.files[kSlot1].size() <= kMaxSaveRecordBytes);
  }
}

TEST_CASE("the game: a restart confirmed before a remount revealed an oversized file writes nothing") {
  // As the later-format case above (review B1-2), for the other kind of kept
  // file: the check after the remount takes both.
  MemoryStorage content = miniContent();
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", at("hall"));
  card.files[kSlot1] = kOversized;
  const auto before = card.files;
  RemovableStorage saves(card);
  saves.pull();
  saves.insert();
  Game g(content, saves, kMini);
  REQUIRE(g.snapshot().screen == "error");
  press(g, Key::Escape);
  type(g, "2");
  REQUIRE_FALSE(shows(g, "That includes"));
  press(g, Key::Enter);
  CHECK(g.snapshot().error.rfind("Save file mini/slot1/solo.sav is too large", 0) == 0);
  CHECK(shows(g, "Nothing was done"));
  CHECK(card.files == before);
}

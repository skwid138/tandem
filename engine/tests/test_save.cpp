#include <doctest.h>

#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "save.hpp"
#include "support.hpp"

using namespace tandem::detail;
using tandem::test::FaultyStorage;
using tandem::test::MemoryStorage;

namespace {

// A distinct, recognisable state per step number.
PortableState stepState(int n) {
  PortableState s;
  s.scene = "room" + std::to_string(n);
  s.flags = {"a_flag", "step" + std::to_string(n)};
  if (n % 2 == 1) {
    s.items = {"lamp"};
  }
  return s;
}

bool sameState(const PortableState& a, const PortableState& b) {
  return a.scene == b.scene && a.flags == b.flags && a.items == b.items;
}

// Whether `path` on the card holds a record of `state`.
bool sameStateIn(const MemoryStorage& card, const std::string& path, const PortableState& state) {
  const auto it = card.files.find(path);
  SaveRecord r;
  return it != card.files.end() && decodeSaveRecord(it->second, "mini", "solo", r) && sameState(r.state, state);
}

// Gives a body (everything before the crc line) a valid crc line, so tests
// can build records that are intact but wrong in another way.
std::string reseal(const std::string& body) {
  char hex[9];
  std::snprintf(hex, sizeof hex, "%08x", static_cast<unsigned>(crc32(body)));
  return body + "crc " + hex + "\n";
}

std::string bodyOf(const std::string& record) { return record.substr(0, record.rfind("crc ")); }

const std::string kSlot0 = "mini/slot0/solo.sav";
const std::string kSlot1 = "mini/slot1/solo.sav";

// Opens the role's slots on `storage` as a freshly started game would.
SaveSlots::Found reopen(MemoryStorage& storage, PortableState& out) {
  SaveSlots slots(storage);
  return slots.open("mini", "solo", out);
}

}  // namespace

TEST_CASE("slot paths are <adventure>/slot<n>/<role>.sav under the saves root") {
  CHECK(slotPath("example", "archivist", 0) == "example/slot0/archivist.sav");
  CHECK(slotPath("example", "archivist", 1) == "example/slot1/archivist.sav");
}

TEST_CASE("every sequence the encoder can write decodes, up to 2^64 - 1") {
  for (std::uint64_t seq : {std::uint64_t{1}, std::uint64_t{9999999999999999999u}, std::uint64_t{10000000000000000000u},
                            std::uint64_t{18446744073709551615u}}) {
    CAPTURE(seq);
    SaveRecord back;
    REQUIRE(decodeSaveRecord(encodeSaveRecord(seq, "mini", "solo", stepState(1)), "mini", "solo", back));
    CHECK(back.sequence == seq);
  }
}

TEST_CASE("after a crafted 19-digit sequence, saves stay loadable") {
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(9999999999999999999u, "mini", "solo", stepState(1));
  SaveSlots slots(card);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
  REQUIRE(slots.save(stepState(2)));  // sequence 10^19: 20 digits
  CHECK(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(2)));
}

TEST_CASE("after the largest sequence there is no next one: save refuses rather than write garbage") {
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(18446744073709551615u, "mini", "solo", stepState(1));
  SaveSlots slots(card);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
  CHECK_FALSE(slots.save(stepState(2)));
  CHECK(card.files.count(kSlot1) == 0);
  CHECK(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(1)));
}

TEST_CASE("save writes flags and items sorted and once, whatever order it is given") {
  MemoryStorage card;
  SaveSlots slots(card);
  PortableState loaded;
  slots.open("mini", "solo", loaded);
  PortableState messy = stepState(1);
  messy.flags = {"zeta", "alpha", "zeta"};
  messy.items = {"lamp", "key", "lamp"};
  REQUIRE(slots.save(messy));
  REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(loaded.flags == std::vector<std::string>{"alpha", "zeta"});
  CHECK(loaded.items == std::vector<std::string>{"key", "lamp"});
}

TEST_CASE("the read-back must succeed and be this very record, or the save doesn't count") {
  using tandem::ReadResult;
  using tandem::test::okRead;
  using tandem::test::statusRead;
  struct Case {
    const char* name;
    std::function<ReadResult(const std::string&, const ReadResult&)> filter;
  };
  // Each filter garbles only the read-back of save 2, in slot 1.
  const Case cases[] = {
      {"the read-back fails", [](const std::string& p, const ReadResult& d) {
         return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;
       }},
      {"the read-back is missing", [](const std::string& p, const ReadResult& d) {
         return p == kSlot1 ? statusRead(ReadResult::Status::Missing) : d;
       }},
      {"same length, one byte different", [](const std::string& p, const ReadResult& d) {
         if (p != kSlot1 || !d.ok()) {
           return d;
         }
         std::string x = d.data;
         x[20] = static_cast<char>(x[20] ^ 0x01);
         return okRead(x);
       }},
      {"a failed read, even with the right bytes", [](const std::string& p, const ReadResult& d) {
         ReadResult r = d;
         if (p == kSlot1) {
           r.status = ReadResult::Status::Failed;  // the data of a failed read means nothing
         }
         return r;
       }},
      {"an older record of the same state (a stale cache)", [](const std::string& p, const ReadResult& d) {
         return p == kSlot1 && d.ok() ? okRead(encodeSaveRecord(1, "mini", "solo", stepState(2))) : d;
       }},
      {"the same sequence, another scene", [](const std::string& p, const ReadResult& d) {
         PortableState s = stepState(2);
         s.scene = "elsewhere";
         return p == kSlot1 && d.ok() ? okRead(encodeSaveRecord(2, "mini", "solo", s)) : d;
       }},
      {"the same sequence, other flags", [](const std::string& p, const ReadResult& d) {
         PortableState s = stepState(2);
         s.flags.push_back("zzz");
         return p == kSlot1 && d.ok() ? okRead(encodeSaveRecord(2, "mini", "solo", s)) : d;
       }},
      {"the same sequence, other items", [](const std::string& p, const ReadResult& d) {
         PortableState s = stepState(2);
         s.items = {"lamp"};
         return p == kSlot1 && d.ok() ? okRead(encodeSaveRecord(2, "mini", "solo", s)) : d;
       }},
  };
  for (const Case& c : cases) {
    CAPTURE(c.name);
    MemoryStorage card;
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    slots.open("mini", "solo", loaded);
    REQUIRE(slots.save(stepState(1)));  // slot 0, sequence 1
    // Only the read-back: the check before the write (review round 4, R2)
    // would refuse on a failed read and never reach it.
    const int before = storage.writes;
    storage.readFilter = [&storage, before, &c](const std::string& p, const ReadResult& d) {
      return storage.writes > before ? c.filter(p, d) : d;
    };
    CHECK_FALSE(slots.save(stepState(2)));  // slot 1: written, but not verified
    CHECK(storage.writes == before + 1);
    storage.readFilter = nullptr;
    // Not believed, so slot 1 is still the target, and a torn retry there
    // leaves slot 0's record.
    storage.fault = {storage.writes + 1, 10, false, false, true};
    CHECK_FALSE(slots.save(stepState(3)));
    CHECK(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(1)));
  }
}

TEST_CASE("a card that acknowledges writes it then loses: seen, nothing more is written; hidden, it defeats the scheme") {
  // The contract says write() returns true only once the data is on the
  // medium. A card whose controller loses acknowledged writes breaks that
  // (ADR-0004, residual risks). Since review round 4 (R2) the next save
  // reads the slots first: if the loss shows, it refuses rather than write
  // over the last good record. If the card's reads come from a cache that
  // still shows the lost record, no host-side check can see it, and a torn
  // write then loses both slots. Only hardware testing can bound it [HW].
  for (const bool cacheHidesIt : {false, true}) {
    CAPTURE(cacheHidesIt);
    MemoryStorage card;
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    slots.open("mini", "solo", loaded);
    REQUIRE(slots.save(stepState(1)));  // slot 0
    REQUIRE(slots.save(stepState(2)));  // slot 1
    const std::string slot1Before = card.files[kSlot1];
    REQUIRE(slots.save(stepState(3)));  // slot 0, verified...
    const std::string cached = card.files[kSlot0];
    card.files[kSlot0] = "";  // ...then lost by the card
    if (cacheHidesIt) {
      storage.readFilter = [cached](const std::string& p, const tandem::ReadResult& d) {
        return p == kSlot0 ? tandem::test::okRead(cached) : d;
      };
    }
    storage.fault = {storage.writes + 1, 15, false, false, true};
    CHECK_FALSE(slots.save(stepState(4)));  // slot 1 would tear
    if (cacheHidesIt) {
      CHECK(reopen(card, loaded) == SaveSlots::Found::Unreadable);  // both slots are gone
      CHECK(slot1Before != card.files[kSlot1]);
    } else {
      CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
      CHECK(card.files[kSlot1] == slot1Before);
      REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
      CHECK(sameState(loaded, stepState(2)));
    }
  }
}

TEST_CASE("crc32 is the IEEE CRC-32 (zlib's)") {
  CHECK(crc32("") == 0u);
  CHECK(crc32("123456789") == 0xCBF43926u);
  CHECK(crc32("The quick brown fox jumps over the lazy dog") == 0x414FA339u);
}

TEST_CASE("a save record has the documented text form") {
  PortableState s;
  s.scene = "reading_room";
  s.flags = {"cabinet_open", "read_botany"};
  s.items = {"note"};
  const std::string record = encodeSaveRecord(12, "example", "archivist", s);
  const std::string body =
      "tandem-save 1\nseq 12\nadventure example\nrole archivist\nscene reading_room\n"
      "flags cabinet_open read_botany\nitems note\n";
  CHECK(record == reseal(body));
  PortableState empty;
  empty.scene = "start";
  CHECK(bodyOf(encodeSaveRecord(1, "a", "b", empty)) == "tandem-save 1\nseq 1\nadventure a\nrole b\nscene start\nflags\nitems\n");
}

TEST_CASE("records round-trip") {
  for (int n = 0; n < 4; ++n) {
    const std::string record = encodeSaveRecord(static_cast<std::uint64_t>(n) * 1000 + 7, "mini", "solo", stepState(n));
    SaveRecord back;
    REQUIRE(decodeSaveRecord(record, "mini", "solo", back));
    CHECK(back.sequence == static_cast<std::uint64_t>(n) * 1000 + 7);
    CHECK(sameState(back.state, stepState(n)));
  }
}

TEST_CASE("decoding rejects every truncation and every single-byte change") {
  const std::string record = encodeSaveRecord(5, "mini", "solo", stepState(3));
  SaveRecord out;
  for (std::size_t k = 0; k < record.size(); ++k) {
    CAPTURE(k);
    CHECK_FALSE(decodeSaveRecord(record.substr(0, k), "mini", "solo", out));
    std::string flipped = record;
    flipped[k] = static_cast<char>(flipped[k] ^ 0x01);
    CHECK_FALSE(decodeSaveRecord(flipped, "mini", "solo", out));
    std::string replacedByte = record;
    replacedByte[k] = replacedByte[k] == 'x' ? 'y' : 'x';
    CHECK_FALSE(decodeSaveRecord(replacedByte, "mini", "solo", out));
  }
  CHECK_FALSE(decodeSaveRecord(record + "x", "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(record + record, "mini", "solo", out));
}

TEST_CASE("decoding rejects intact records that aren't this role's known format") {
  const std::string body = bodyOf(encodeSaveRecord(5, "mini", "solo", stepState(3)));
  SaveRecord out;
  REQUIRE(decodeSaveRecord(reseal(body), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(body), "other", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(body), "mini", "other", out));
  CHECK_FALSE(decodeSaveRecord(reseal(body), "min", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal("tandem-save 2" + body.substr(13)), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal("tandem-save 10" + body.substr(13)), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(body + "extra line\n"), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "seq 5", "seq 5a")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "seq 5", "seq ")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "seq 5", "seq 18446744073709551616")), "mini",
                               "solo", out));  // 2^64: overflows
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "seq 5", "seq 05")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "seq 5", "seq 0")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "seq 5", "seq -5")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "seq 5", "seq 5 ")), "mini", "solo", out));
  // Lists are sorted and hold each name once, as the encoder writes them.
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "flags a_flag step3", "flags step3 a_flag")), "mini",
                               "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "flags a_flag step3", "flags a_flag a_flag")),
                               "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "items lamp", "items lamp lamp")), "mini", "solo",
                               out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "items lamp", "items Lamp")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "items lamp", "items lamp ")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "items lamp", "items  lamp")), "mini", "solo", out));
  // A key must be the whole word: "flagsX" is not "flags".
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "flags a_flag", "flagsX a_flag")), "mini", "solo",
                               out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "items lamp", "itemsX lamp")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "seq 5", "seqX 5")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "scene room3", "scenery room3")), "mini", "solo",
                               out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "a_flag", "A_flag")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "a_flag ", "a_flag  ")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "scene room3", "scene ")), "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord(reseal(tandem::test::replaced(body, "flags", "items")), "mini", "solo", out));
  // The crc line itself must be exact.
  std::string upper = reseal(body);
  const std::size_t hexAt = upper.rfind("crc ") + 4;
  bool hasLetter = false;
  for (std::size_t i = hexAt; i < upper.size() - 1; ++i) {
    if (upper[i] >= 'a' && upper[i] <= 'f') {
      upper[i] = static_cast<char>(upper[i] - 'a' + 'A');
      hasLetter = true;
    }
  }
  if (hasLetter) {
    CHECK_FALSE(decodeSaveRecord(upper, "mini", "solo", out));
  }
  CHECK_FALSE(decodeSaveRecord("", "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord("tandem-save 1\n", "mini", "solo", out));
  CHECK_FALSE(decodeSaveRecord("\x00\xff garbage \n\n\n", "mini", "solo", out));
}

TEST_CASE("saves alternate between the slots with increasing sequence numbers") {
  MemoryStorage storage;
  SaveSlots slots(storage);
  PortableState loaded;
  CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Nothing);
  REQUIRE(slots.save(stepState(1)));
  CHECK(storage.files.count(kSlot0) == 1);
  CHECK(storage.files.count(kSlot1) == 0);
  REQUIRE(slots.save(stepState(2)));
  REQUIRE(slots.save(stepState(3)));
  SaveRecord r0;
  SaveRecord r1;
  REQUIRE(decodeSaveRecord(storage.files[kSlot0], "mini", "solo", r0));
  REQUIRE(decodeSaveRecord(storage.files[kSlot1], "mini", "solo", r1));
  CHECK(r0.sequence == 3);
  CHECK(r1.sequence == 2);
  CHECK(reopen(storage, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(3)));
}

TEST_CASE("open loads the higher sequence whichever slot holds it, and saves over the other") {
  for (int newer = 0; newer < 2; ++newer) {
    CAPTURE(newer);
    MemoryStorage storage;
    const std::string& newerPath = newer == 0 ? kSlot0 : kSlot1;
    const std::string& olderPath = newer == 0 ? kSlot1 : kSlot0;
    storage.files[newerPath] = encodeSaveRecord(41, "mini", "solo", stepState(2));
    storage.files[olderPath] = encodeSaveRecord(40, "mini", "solo", stepState(1));
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(2)));
    REQUIRE(slots.save(stepState(3)));
    SaveRecord r;
    REQUIRE(decodeSaveRecord(storage.files[olderPath], "mini", "solo", r));
    CHECK(r.sequence == 42);
    CHECK(sameState(r.state, stepState(3)));
    CHECK(storage.files[newerPath] == encodeSaveRecord(41, "mini", "solo", stepState(2)));
  }
}

TEST_CASE("equal sequences, which this engine never writes, resolve to slot 0") {
  MemoryStorage storage;
  storage.files[kSlot0] = encodeSaveRecord(9, "mini", "solo", stepState(1));
  storage.files[kSlot1] = encodeSaveRecord(9, "mini", "solo", stepState(2));
  PortableState loaded;
  REQUIRE(reopen(storage, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(1)));
}

TEST_CASE("an invalid slot is ignored; with no valid slot the role starts fresh") {
  struct Case {
    const char* name;
    std::string slot0;
    bool has0;
    std::string slot1;
    bool has1;
    SaveSlots::Found expected;
    int expectedStep;
  };
  const std::string good = encodeSaveRecord(7, "mini", "solo", stepState(1));
  const std::string newerGood = encodeSaveRecord(8, "mini", "solo", stepState(2));
  const std::string corrupt = tandem::test::replaced(newerGood, "step2", "step9");
  const std::string newerFormat = reseal("tandem-save 2" + bodyOf(encodeSaveRecord(99, "mini", "solo", stepState(3))).substr(13));
  const std::string otherRole = encodeSaveRecord(99, "mini", "other", stepState(3));
  const std::string otherAdventure = encodeSaveRecord(99, "maxi", "solo", stepState(3));
  const Case cases[] = {
      {"missing slot 1", good, true, "", false, SaveSlots::Found::Record, 1},
      {"missing slot 0", "", false, good, true, SaveSlots::Found::Record, 1},
      {"newer slot corrupt", good, true, corrupt, true, SaveSlots::Found::Record, 1},
      {"newer slot empty", good, true, "", true, SaveSlots::Found::Record, 1},
      {"newer slot truncated", good, true, newerGood.substr(0, 30), true, SaveSlots::Found::Record, 1},
      // Kept, not ignored: a later format's record (amendment of 2026-12-13).
      {"newer slot a later format", good, true, newerFormat, true, SaveSlots::Found::Unavailable, -1},
      {"newer slot another role's", good, true, otherRole, true, SaveSlots::Found::Record, 1},
      {"newer slot another adventure's", otherAdventure, true, good, true, SaveSlots::Found::Record, 1},
      {"both invalid", corrupt, true, "garbage", true, SaveSlots::Found::Unreadable, -1},
      {"one empty file", "", true, "", false, SaveSlots::Found::Unreadable, -1},
      {"no files", "", false, "", false, SaveSlots::Found::Nothing, -1},
  };
  for (const Case& c : cases) {
    CAPTURE(c.name);
    MemoryStorage storage;
    if (c.has0) {
      storage.files[kSlot0] = c.slot0;
    }
    if (c.has1) {
      storage.files[kSlot1] = c.slot1;
    }
    PortableState loaded;
    loaded.scene = "untouched";
    CHECK(reopen(storage, loaded) == c.expected);
    if (c.expectedStep >= 0) {
      CHECK(sameState(loaded, stepState(c.expectedStep)));
    } else {
      CHECK(loaded.scene == "untouched");
    }
  }
}

TEST_CASE("a torn write at any byte offset leaves the last good state") {
  // History: `before` good saves, then save number before+1 tears after
  // keepBytes bytes and the power goes. The next start must load the state
  // of save `before` (or the new state if every byte made it).
  for (int before = 0; before <= 3; ++before) {
    const std::string next = encodeSaveRecord(static_cast<std::uint64_t>(before) + 1, "mini", "solo",
                                              stepState(before + 1));
    for (std::size_t keep = 0; keep <= next.size(); ++keep) {
      for (bool overOld : {false, true}) {
        CAPTURE(before);
        CAPTURE(keep);
        CAPTURE(overOld);
        MemoryStorage card;
        FaultyStorage storage(card);
        SaveSlots slots(storage);
        PortableState loaded;
        slots.open("mini", "solo", loaded);
        for (int n = 1; n <= before; ++n) {
          REQUIRE(slots.save(stepState(n)));
        }
        storage.fault = {storage.writes + 1, keep, overOld, false, true};
        CHECK_FALSE(slots.save(stepState(before + 1)));

        // Save n goes to slot (n - 1) % 2. An in-place overwrite whose
        // missing tail happens to equal the old bytes (same-length records
        // whose CRCs end alike) leaves the complete new record: then the new
        // state is the right answer.
        const std::string& target = before % 2 == 0 ? kSlot0 : kSlot1;
        const bool landed = card.files[target] == next;
        CHECK((landed || keep < next.size()));
        const SaveSlots::Found found = reopen(card, loaded);
        if (landed) {
          REQUIRE(found == SaveSlots::Found::Record);
          CHECK(sameState(loaded, stepState(before + 1)));
        } else if (before == 0) {
          // Nothing good existed yet: a fresh start, noticed if a file was left.
          CHECK(found == (card.files.count(kSlot0) != 0 ? SaveSlots::Found::Unreadable : SaveSlots::Found::Nothing));
        } else {
          REQUIRE(found == SaveSlots::Found::Record);
          CHECK(sameState(loaded, stepState(before)));
        }
      }
    }
  }
}

TEST_CASE("a failed write never costs the good slot; the next save retries the same slot") {
  MemoryStorage card;
  FaultyStorage storage(card);
  SaveSlots slots(storage);
  PortableState loaded;
  slots.open("mini", "solo", loaded);
  REQUIRE(slots.save(stepState(1)));  // slot 0
  REQUIRE(slots.save(stepState(2)));  // slot 1
  const std::string good = card.files[kSlot1];
  // Slot 0 is next. The write fails part-way and says so; play goes on.
  storage.fault = {storage.writes + 1, 20, false, false, false};
  CHECK_FALSE(slots.save(stepState(3)));
  CHECK(card.files[kSlot1] == good);
  storage.failAllWrites = true;
  CHECK_FALSE(slots.save(stepState(4)));
  CHECK_FALSE(slots.save(stepState(5)));
  CHECK(card.files[kSlot1] == good);
  CHECK(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(2)));
  storage.failAllWrites = false;
  REQUIRE(slots.save(stepState(6)));  // retries slot 0 with sequence 3
  SaveRecord r;
  REQUIRE(decodeSaveRecord(card.files[kSlot0], "mini", "solo", r));
  CHECK(r.sequence == 3);
  CHECK(card.files[kSlot1] == good);
  CHECK(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(6)));
}

TEST_CASE("a write that claims success but didn't stick is caught by reading it back") {
  MemoryStorage card;
  FaultyStorage storage(card);
  SaveSlots slots(storage);
  PortableState loaded;
  slots.open("mini", "solo", loaded);
  REQUIRE(slots.save(stepState(1)));  // slot 0, the last good record
  // Slot 1: the card says yes, but only 10 bytes landed.
  storage.fault = {storage.writes + 1, 10, false, true, false};
  CHECK_FALSE(slots.save(stepState(2)));
  // So slot 1 is still the target. If the bad write had been believed, this
  // save would go to slot 0 and its tear would lose everything.
  storage.fault = {storage.writes + 1, 15, false, false, true};
  CHECK_FALSE(slots.save(stepState(3)));
  CHECK(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(1)));
}

TEST_CASE("bad bytes at start fall back to the other slot or a fresh start") {
  MemoryStorage card;
  {
    SaveSlots slots(card);
    PortableState ignored;
    slots.open("mini", "solo", ignored);
    REQUIRE(slots.save(stepState(1)));
    REQUIRE(slots.save(stepState(2)));  // slot 1 is newest
  }
  using tandem::ReadResult;
  using tandem::test::okRead;
  using tandem::test::statusRead;
  using Filter = std::function<ReadResult(const std::string&, const ReadResult&)>;
  const Filter truncateNewest = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 && d.ok() ? okRead(d.data.substr(0, d.data.size() / 2)) : d;
  };
  const Filter corruptNewest = [](const std::string& p, const ReadResult& d) {
    if (p != kSlot1 || !d.ok()) {
      return d;
    }
    std::string bad = d.data;
    bad[bad.size() / 2] = static_cast<char>(bad[bad.size() / 2] ^ 0x20);
    return okRead(bad);
  };
  const Filter garbageNewest = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? okRead(std::string(300, '\xA5')) : d;
  };
  const Filter missingNewest = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? statusRead(ReadResult::Status::Missing) : d;
  };
  const Filter tooLargeNewest = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? statusRead(ReadResult::Status::TooLarge) : d;
  };
  const Filter garbageBoth = [](const std::string&, const ReadResult&) { return okRead("tandem-save 1\nseq 9\n"); };
  // A newest slot that can't be read at all is another matter (review
  // round 4, R1): see "a slot that can't be read beside a readable one".
  // So is an oversized one since 2026-12-13: kept as possibly a later
  // version's record (test_save_protection.cpp).
  for (const Filter& f : {truncateNewest, corruptNewest, garbageNewest, missingNewest}) {
    FaultyStorage storage(card);
    storage.readFilter = f;
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(1)));
  }
  FaultyStorage storage(card);
  storage.readFilter = garbageBoth;
  SaveSlots slots(storage);
  PortableState loaded;
  CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unreadable);
  // An oversized newest slot holds the role (amendment of 2026-12-13): it
  // may be a later version's record, and isn't read.
  FaultyStorage s1(card);
  s1.readFilter = tooLargeNewest;
  SaveSlots slots1(s1);
  CHECK(slots1.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  CHECK(slots1.problem() == SaveSlots::Problem::TooLarge);
  // Both oversized: likewise, where before the role started fresh
  // (Unreadable) and soon wrote over both.
  FaultyStorage s2(card);
  s2.readFilter = [](const std::string&, const ReadResult&) { return statusRead(ReadResult::Status::TooLarge); };
  SaveSlots slots2(s2);
  CHECK(slots2.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
}

TEST_CASE("slots that can't be read, with no valid record, are unavailable: nothing is saved over them") {
  MemoryStorage card;
  {
    SaveSlots slots(card);
    PortableState ignored;
    slots.open("mini", "solo", ignored);
    REQUIRE(slots.save(stepState(1)));
    REQUIRE(slots.save(stepState(2)));  // slot 1 is newest
  }
  const auto before = card.files;
  using tandem::ReadResult;
  using tandem::test::okRead;
  using tandem::test::statusRead;
  using Filter = std::function<ReadResult(const std::string&, const ReadResult&)>;
  struct Case {
    const char* name;
    Filter filter;
    std::string firstUnreadable;
  };
  const Case cases[] = {
      {"both fail", [](const std::string&, const ReadResult&) { return statusRead(ReadResult::Status::Failed); },
       kSlot0},
      {"the newest fails, the other is corrupt",
       [](const std::string& p, const ReadResult&) {
         return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : okRead("tandem-save 1\nseq 1\n");
       },
       kSlot1},
      {"one fails, the other is missing",
       [](const std::string& p, const ReadResult&) {
         return statusRead(p == kSlot0 ? ReadResult::Status::Failed : ReadResult::Status::Missing);
       },
       kSlot0},
  };
  for (const Case& c : cases) {
    CAPTURE(c.name);
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);  // usable, until opened again
    storage.readFilter = c.filter;
    CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    CHECK(slots.unreadablePath() == c.firstUnreadable);
    CHECK_FALSE(slots.isFor("mini", "solo"));  // so a caller opens them again
    CHECK_FALSE(slots.save(stepState(3)));
    CHECK(storage.writes == 0);
    CHECK(card.files == before);
    // Readable again: the newest record loads, and saving follows it.
    storage.readFilter = nullptr;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(2)));
    CHECK(slots.isFor("mini", "solo"));
    CHECK(slots.unreadablePath().empty());
  }
}

TEST_CASE("a confirmed restart writes over whatever the slots hold, and is done only when nothing old can come back") {
  MemoryStorage card;
  {
    SaveSlots slots(card);
    PortableState ignored;
    slots.open("mini", "solo", ignored);
    REQUIRE(slots.save(stepState(1)));
    REQUIRE(slots.save(stepState(2)));  // slot 1 is newest
  }
  const auto before = card.files;
  using tandem::ReadResult;
  using tandem::test::statusRead;
  // Every slot read fails while the slot holds its old bytes: damaged files
  // that the card replaces once they are written again.
  const auto failWhileOld = [&card, &before](const std::string& p, const ReadResult& d) {
    const auto now = card.files.find(p);
    const auto old = before.find(p);
    return now != card.files.end() && old != before.end() && now->second == old->second
               ? statusRead(ReadResult::Status::Failed)
               : d;
  };

  SUBCASE("neither slot readable, both writes verify: both hold the fresh state, numbered from 1") {
    FaultyStorage storage(card);
    storage.readFilter = failWhileOld;
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    CHECK_FALSE(slots.save(stepState(7)));  // only the restart, the player's own choice, writes
    CHECK(storage.writes == 0);
    CHECK(slots.restart(stepState(0)).done);
    CHECK(storage.writes == 2);
    std::uint64_t sequence = 0;
    for (const std::string& path : {kSlot0, kSlot1}) {
      SaveRecord r;
      REQUIRE(decodeSaveRecord(card.files[path], "mini", "solo", r));
      CHECK(sameState(r.state, stepState(0)));
      CHECK(r.sequence == ++sequence);
    }
    CHECK(slots.isFor("mini", "solo"));
    CHECK(slots.save(stepState(5)));  // saving goes on after it, over slot 0
    SaveRecord r;
    REQUIRE(decodeSaveRecord(card.files[kSlot0], "mini", "solo", r));
    CHECK(r.sequence == 3);
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(5)));
  }
  SUBCASE("the second write never reaches the slot that can't be read: not done, and it says what's left") {
    FaultyStorage storage(card);
    storage.readFilter = [&card, &before](const std::string& p, const ReadResult& d) {
      if (p == kSlot1) {
        return statusRead(ReadResult::Status::Failed);
      }
      const auto now = card.files.find(p);
      const auto old = before.find(p);
      return now != card.files.end() && old != before.end() && now->second == old->second
                 ? statusRead(ReadResult::Status::Failed)
                 : d;
    };
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    storage.fault = {2, 0, true, false, false};  // slot 1 keeps its old bytes
    const SaveSlots::Restarted r = slots.restart(stepState(0));
    CHECK_FALSE(r.done);
    CHECK_FALSE(r.kept);  // nothing could be read to keep
    CHECK(r.unknown);
    CHECK(r.freshLeft);   // slot 0 holds the fresh state
    CHECK(slots.unreadablePath() == kSlot1);
    CHECK(card.files[kSlot1] == before.at(kSlot1));
    // Still closed: nothing is saved until the slots are opened again.
    const int writes = storage.writes;
    CHECK_FALSE(slots.isFor("mini", "solo"));
    CHECK_FALSE(slots.save(stepState(7)));
    CHECK(storage.writes == writes);
    // Once slot 1 reads again, its progress outranks the fresh start.
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(2)));
  }
  SUBCASE("a torn write whose write failed counts as not cleared (P4), though the other slot is fresh") {
    FaultyStorage storage(card);
    storage.readFilter = failWhileOld;
    storage.fault = {2, 30, false, false, false};  // slot 1 keeps 30 bytes, and the write says it failed
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    const SaveSlots::Restarted r = slots.restart(stepState(0));
    CHECK_FALSE(r.done);
    CHECK_FALSE(r.unknown);
    CHECK(r.freshLeft);
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(0)));  // as the screen says: the other file holds the fresh start
  }
  SUBCASE("a refused write and a misread that shows no record: not cleared (P4, the reviewer's PROBE E)") {
    // Slot 1, the newest, fails at open; afterwards its reads return
    // garbage, though it still holds its record.
    FaultyStorage storage(card);
    int slot1Reads = 0;
    storage.readFilter = [&slot1Reads](const std::string& p, const ReadResult& d) {
      if (p != kSlot1) {
        return d;
      }
      ++slot1Reads;
      return slot1Reads == 1 ? statusRead(ReadResult::Status::Failed) : tandem::test::okRead("tandem-save 1\nseq 4");
    };
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    storage.fault = {1, 0, true, false, false};  // slot 1's write is refused: nothing changes
    // Slot 0 can be read: it is kept for last, so slot 1 is written first.
    const SaveSlots::Restarted r = slots.restart(stepState(0));
    CHECK_FALSE(r.done);
    CHECK(r.kept);
    CHECK(card.files[kSlot0] == before.at(kSlot0));
    storage.readFilter = nullptr;
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(2)));  // the restart wasn't reported done
  }
  SUBCASE("with nothing readable, a refused write and a misread: not cleared either") {
    FaultyStorage storage(card);
    storage.readFilter = [&card, &before](const std::string& p, const ReadResult& d) {
      const auto now = card.files.find(p);
      const bool old = now != card.files.end() && now->second == before.at(p);
      return old ? tandem::test::okRead("tandem-save 1\nseq 4") : d;  // the old records read as garbage
    };
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unreadable);
    storage.fault = {1, 0, true, false, false};  // slot 0's write is refused
    CHECK_FALSE(slots.restart(stepState(0)).done);
    CHECK(card.files[kSlot1] == before.at(kSlot1));  // stopped there: slot 1 untouched
  }
  SUBCASE("the newest readable record is written last: a failure before it leaves it untouched (U1)") {
    FaultyStorage storage(card);
    storage.readFilter = [](const std::string& p, const ReadResult& d) {
      return p == kSlot0 ? statusRead(ReadResult::Status::Failed) : d;  // even once rewritten
    };
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    const SaveSlots::Restarted r = slots.restart(stepState(0));
    CHECK_FALSE(r.done);
    CHECK(r.kept);
    CHECK(r.unknown);  // slot 0 couldn't be read back
    CHECK(slots.unreadablePath() == kSlot0);
    CHECK(card.files[kSlot1] == before.at(kSlot1));
    CHECK(slots.hasReadableRecord());  // still what the player can play on from
    const SaveSlots::Consent agreed = slots.consent();
    REQUIRE(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(2)));  // the real save, not the fresh start
  }
  SUBCASE("a write to the other slot that's refused and changes nothing: kept, and it loads as before") {
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    storage.failAllWrites = true;
    const SaveSlots::Restarted r = slots.restart(stepState(0));
    CHECK_FALSE(r.done);
    CHECK(r.kept);
    CHECK_FALSE(r.unknown);
    CHECK(card.files == before);
    storage.failAllWrites = false;
    CHECK(slots.save(stepState(3)));  // the slots stay as they were: saving goes on
  }
  SUBCASE("a readable newest record and a refused second write: done, the fresh state above it") {
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    storage.fault = {2, 5, false, false, false};  // slot 1, the newest, tears
    CHECK(slots.restart(stepState(0)).done);
    CHECK(slots.save(stepState(6)));
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(6)));
  }
  SUBCASE("a write that lands but reports failure reads back as written: it counts (P5, PROBE D)") {
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    storage.fault = {1, 100000, false, false, false};
    CHECK(slots.restart(stepState(0)).done);
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(0)));
  }
  SUBCASE("both writes tear: nothing fresh, so it isn't done, and it stops at the first") {
    // Every write keeps only its first 10 bytes and fails.
    struct Tearing : tandem::Storage {
      FaultyStorage& reads;
      MemoryStorage& card;
      Tearing(FaultyStorage& r, MemoryStorage& c) : reads(r), card(c) {}
      ReadResult read(const std::string& path, std::size_t maxBytes) override { return reads.read(path, maxBytes); }
      bool write(const std::string& path, const std::string& data) override {
        card.files[path] = data.substr(0, 10);
        return false;
      }
    };
    FaultyStorage faulty(card);
    faulty.readFilter = failWhileOld;
    Tearing storage(faulty, card);
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    CHECK_FALSE(slots.restart(stepState(0)).done);
    CHECK_FALSE(slots.isFor("mini", "solo"));
    CHECK(card.files[kSlot1] == before.at(kSlot1));
    CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  }
  SUBCASE("a slot that never reads, even rewritten: not done, and the other slot is left as it was") {
    FaultyStorage storage(card);
    storage.readFilter = [&failWhileOld](const std::string& p, const ReadResult& d) {
      return p == kSlot0 ? statusRead(ReadResult::Status::Failed) : failWhileOld(p, d);
    };
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    CHECK_FALSE(slots.restart(stepState(0)).done);
    CHECK(slots.unreadablePath() == kSlot0);
    CHECK(card.files[kSlot1] == before.at(kSlot1));
    CHECK_FALSE(slots.isFor("mini", "solo"));
  }
  SUBCASE("neither slot takes it: refused, the first named, and the slots stay closed") {
    FaultyStorage storage(card);
    storage.readFilter = failWhileOld;
    storage.failAllWrites = true;
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    CHECK_FALSE(slots.restart(stepState(0)).done);
    CHECK(slots.unreadablePath() == kSlot0);
    const int writes = storage.writes;
    CHECK_FALSE(slots.save(stepState(7)));
    CHECK(storage.writes == writes);
    CHECK_FALSE(slots.isFor("mini", "solo"));
  }
  SUBCASE("beside a readable newest, the other slot reading back empty isn't enough to touch the newest") {
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    storage.fault = {1, 0, false, true, false};  // slot 0 left empty, the write "landed"
    const SaveSlots::Restarted r = slots.restart(stepState(0));
    CHECK_FALSE(r.done);
    CHECK(r.kept);
    CHECK(card.files[kSlot1] == before.at(kSlot1));
  }
  SUBCASE("with nothing readable, both slots left empty by writes that said they landed: not done (U8)") {
    FaultyStorage storage(card);
    storage.readFilter = failWhileOld;
    PortableState loaded;
    struct Emptying : tandem::Storage {
      FaultyStorage& inner;
      MemoryStorage& card;
      Emptying(FaultyStorage& i, MemoryStorage& c) : inner(i), card(c) {}
      ReadResult read(const std::string& path, std::size_t maxBytes) override { return inner.read(path, maxBytes); }
      bool write(const std::string& path, const std::string&) override {
        card.files[path] = "";
        return true;
      }
    } emptying(storage, card);
    SaveSlots onEmptying(emptying);
    REQUIRE(onEmptying.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    CHECK_FALSE(onEmptying.restart(stepState(0)).done);
  }
  SUBCASE("with nothing readable, the slot that can't be read is written first") {
    // Slot 1 never reads; slot 0 holds garbage. Written first, slot 1 fails,
    // and slot 0 is left alone: no fresh state to pass for a readable save.
    card.files[kSlot0] = "garbage";
    FaultyStorage storage(card);
    storage.readFilter = [](const std::string& p, const ReadResult& d) {
      return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;
    };
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    const SaveSlots::Restarted r = slots.restart(stepState(0));
    CHECK_FALSE(r.done);
    CHECK_FALSE(r.freshLeft);
    CHECK(slots.unreadablePath() == kSlot1);
    CHECK(card.files[kSlot0] == "garbage");
  }
  SUBCASE("a crafted record with the largest sequence is replaced like any old progress") {
    for (const bool lastWriteRefused : {false, true}) {
      CAPTURE(lastWriteRefused);
      card.files = before;
      card.files[kSlot1] = encodeSaveRecord(18446744073709551615u, "mini", "solo", stepState(70));
      FaultyStorage storage(card);
      SaveSlots slots(storage);
      PortableState loaded;
      REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
      if (lastWriteRefused) {
        storage.fault = {2, 0, true, false, false};  // the crafted record's slot keeps it
      }
      const SaveSlots::Restarted r = slots.restart(stepState(0));
      CHECK(r.done == !lastWriteRefused);  // nothing numbers above it: it must be replaced
      REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
      CHECK(sameState(loaded, r.done ? stepState(0) : stepState(70)));
      if (r.done) {
        CHECK(slots.save(stepState(3)));
      }
    }
  }
  SUBCASE("on readable slots it numbers on from the newest record") {
    SaveSlots slots(card);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    CHECK(slots.restart(stepState(0)).done);
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(0)));
    SaveRecord r;
    REQUIRE(decodeSaveRecord(card.files[kSlot1], "mini", "solo", r));
    CHECK(r.sequence == 4);  // slot 0 got 3, then slot 1, the newest, 4
  }
}

TEST_CASE("slot reads are capped at the record limit, and save never writes more") {
  MemoryStorage card;
  SaveSlots slots(card);
  PortableState loaded;
  slots.open("mini", "solo", loaded);
  CHECK(card.lastMaxBytes == kMaxSaveRecordBytes);
  // A state too big for a record (thousands of flags) is refused, not
  // written as a record open() couldn't read.
  PortableState huge = stepState(1);
  for (int i = 0; i < 600; ++i) {
    huge.flags.push_back("flag_number_" + std::to_string(1000 + i));
  }
  CHECK_FALSE(slots.save(huge));
  CHECK(card.files.empty());
  REQUIRE(slots.save(stepState(2)));
  CHECK(card.files.count(kSlot0) == 1);
}

TEST_CASE("a failed save says why: the record too large, the sequence used up, the storage, or closed slots") {
  using Failure = SaveSlots::Failure;
  MemoryStorage card;
  SaveSlots slots(card);
  PortableState loaded;
  slots.open("mini", "solo", loaded);
  CHECK(slots.lastFailure() == Failure::None);
  PortableState huge = stepState(1);
  for (int i = 0; i < 600; ++i) {
    huge.flags.push_back("flag_number_" + std::to_string(1000 + i));
  }
  CHECK_FALSE(slots.save(huge));
  CHECK(slots.lastFailure() == Failure::TooLarge);  // the content's doing, not the card's
  REQUIRE(slots.save(stepState(2)));
  CHECK(slots.lastFailure() == Failure::None);

  FaultyStorage failing(card);
  SaveSlots onFailing(failing);
  onFailing.open("mini", "solo", loaded);
  failing.failAllWrites = true;
  CHECK_FALSE(onFailing.save(stepState(3)));
  CHECK(onFailing.lastFailure() == Failure::Storage);

  MemoryStorage last;
  last.files[kSlot0] = encodeSaveRecord(18446744073709551615u, "mini", "solo", stepState(1));
  SaveSlots exhausted(last);
  exhausted.open("mini", "solo", loaded);
  CHECK_FALSE(exhausted.save(stepState(2)));
  CHECK(exhausted.lastFailure() == Failure::Exhausted);

  FaultyStorage unreadable(card);
  unreadable.readFilter = [](const std::string&, const tandem::ReadResult&) {
    return tandem::test::statusRead(tandem::ReadResult::Status::Failed);
  };
  SaveSlots closed(unreadable);
  REQUIRE(closed.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  CHECK_FALSE(closed.save(stepState(4)));
  CHECK(closed.lastFailure() == Failure::Closed);
}

TEST_CASE("reset leaves the fresh state in both slots") {
  MemoryStorage card;
  SaveSlots slots(card);
  PortableState loaded;
  slots.open("mini", "solo", loaded);
  REQUIRE(slots.save(stepState(1)));
  REQUIRE(slots.save(stepState(2)));
  REQUIRE(slots.restart(stepState(0)).done);
  for (const std::string& path : {kSlot0, kSlot1}) {
    SaveRecord r;
    REQUIRE(decodeSaveRecord(card.files[path], "mini", "solo", r));
    CHECK(sameState(r.state, stepState(0)));
  }
  CHECK(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(0)));
}

TEST_CASE("a reset torn at any point leaves either the old progress or the fresh state") {
  for (int which = 1; which <= 2; ++which) {
    for (std::size_t keep = 0; keep < 40; keep += 3) {
      CAPTURE(which);
      CAPTURE(keep);
      MemoryStorage card;
      FaultyStorage storage(card);
      SaveSlots slots(storage);
      PortableState loaded;
      slots.open("mini", "solo", loaded);
      REQUIRE(slots.save(stepState(1)));
      REQUIRE(slots.save(stepState(2)));
      storage.fault = {storage.writes + which, keep, true, false, true};
      // Once the first write is verified the reset has happened, whatever
      // becomes of the second.
      CHECK(slots.restart(stepState(0)).done == (which == 2));
      REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
      CHECK(sameState(loaded, which == 1 ? stepState(2) : stepState(0)));
    }
  }
}

// ---- review round 4: what the card holds that this game doesn't know -------

namespace {

using tandem::ReadResult;
using tandem::test::statusRead;

// Two verified saves: slot 0 holds stepState(1) (sequence 1), slot 1 the
// newest, stepState(2) (sequence 2).
MemoryStorage twoSaves() {
  MemoryStorage card;
  SaveSlots slots(card);
  PortableState ignored;
  slots.open("mini", "solo", ignored);
  slots.save(stepState(1));
  slots.save(stepState(2));
  return card;
}

}  // namespace

TEST_CASE("a second restart over unreadable saves can't leave older progress to come back") {
  // Reads of a path fail while it holds these bytes: damaged files that a
  // write replaces.
  MemoryStorage card;
  FaultyStorage storage(card);
  std::map<std::string, std::string> damaged;
  storage.readFilter = [&card, &damaged](const std::string& p, const ReadResult& d) {
    const auto bad = damaged.find(p);
    const auto now = card.files.find(p);
    return bad != damaged.end() && now != card.files.end() && now->second == bad->second
               ? statusRead(ReadResult::Status::Failed)
               : d;
  };
  {
    SaveSlots slots(storage);
    PortableState ignored;
    slots.open("mini", "solo", ignored);
    REQUIRE(slots.save(stepState(1)));
  }
  // The first episode: slot 0 can't be read, and the player starts over.
  damaged[kSlot0] = card.files[kSlot0];
  SaveSlots first(storage);
  PortableState loaded;
  REQUIRE(first.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  REQUIRE(first.restart(stepState(0)).done);
  // Play goes on: stepState(3), the newest, lands in slot 1.
  REQUIRE(first.save(stepState(2)));
  REQUIRE(first.save(stepState(3)));
  SaveRecord newest;
  REQUIRE(decodeSaveRecord(card.files[kSlot1], "mini", "solo", newest));
  REQUIRE(sameState(newest.state, stepState(3)));

  // The second episode: neither slot can be read, and the player starts
  // over again. The write to slot 1 never reaches the card.
  damaged[kSlot0] = card.files[kSlot0];
  damaged[kSlot1] = card.files[kSlot1];
  SaveSlots second(storage);
  REQUIRE(second.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  storage.fault = {storage.writes + 2, 0, true, false, false};
  const bool done = second.restart(stepState(0)).done;
  // Slot 1 reads again, still holding the progress the player discarded.
  damaged.clear();
  REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
  if (done) {
    CHECK(sameState(loaded, stepState(0)));  // a restart reported done stays done
  } else {
    CHECK(sameState(loaded, stepState(3)));  // not done: the progress is as it was
  }
  CHECK_FALSE(done);  // slot 1 still held old progress, unread
}

TEST_CASE("a slot that can't be read beside a readable one holds the role: nothing loads or is saved over it") {
  MemoryStorage card = twoSaves();
  const auto before = card.files;
  for (const std::string& failing : {kSlot0, kSlot1}) {
    CAPTURE(failing);
    FaultyStorage storage(card);
    storage.readFilter = [failing](const std::string& p, const ReadResult& d) {
      return p == failing ? statusRead(ReadResult::Status::Failed) : d;
    };
    SaveSlots slots(storage);
    PortableState loaded;
    loaded.scene = "untouched";
    // The slot that can't be read may hold the newest progress (slot 1
    // does): loading the other would go back, and the next save would
    // overwrite it.
    CHECK(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
    CHECK(loaded.scene == "untouched");
    CHECK(slots.unreadablePath() == failing);
    CHECK_FALSE(slots.isFor("mini", "solo"));
    CHECK_FALSE(slots.save(stepState(3)));
    CHECK(storage.writes == 0);
    CHECK(card.files == before);
  }
}

TEST_CASE("with the player's consent the readable record loads, and the next save replaces the unreadable slot") {
  MemoryStorage card = twoSaves();
  const std::string bad = card.files[kSlot1];
  FaultyStorage storage(card);
  storage.readFilter = [&card, bad](const std::string& p, const ReadResult& d) {
    return p == kSlot1 && card.files[kSlot1] == bad ? statusRead(ReadResult::Status::Failed) : d;
  };
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  CHECK(slots.hasReadableRecord());
  const SaveSlots::Consent agreed = slots.consent();
  CHECK(agreed.slot == 1);
  CHECK(agreed.readable == card.files[kSlot0]);
  REQUIRE(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(1)));
  CHECK(slots.isFor("mini", "solo"));
  CHECK_FALSE(slots.hasReadableRecord());
  CHECK(storage.writes == 0);  // consenting writes nothing; the next save does
  REQUIRE(slots.save(stepState(3)));
  SaveRecord r;
  REQUIRE(decodeSaveRecord(card.files[kSlot1], "mini", "solo", r));
  CHECK(r.sequence == 2);
  CHECK(sameState(r.state, stepState(3)));
  REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(3)));
}

TEST_CASE("consent without a readable record loads nothing, and with both slots readable it changes nothing") {
  MemoryStorage card = twoSaves();
  card.files.erase(kSlot1);  // slot 0 only, and it can't be read
  FaultyStorage storage(card);
  storage.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot0 ? statusRead(ReadResult::Status::Failed) : d;
  };
  SaveSlots slots(storage);
  PortableState loaded;
  loaded.scene = "untouched";
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  CHECK_FALSE(slots.hasReadableRecord());
  SaveSlots::Consent anything;
  anything.slot = 0;
  CHECK(slots.open("mini", "solo", loaded, &anything) == SaveSlots::Found::Unavailable);
  CHECK(loaded.scene == "untouched");
  CHECK_FALSE(slots.save(stepState(3)));
  CHECK(storage.writes == 0);

  MemoryStorage both = twoSaves();
  SaveSlots readable(both);
  REQUIRE(readable.open("mini", "solo", loaded, &anything) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(2)));
  REQUIRE(readable.save(stepState(3)));
  SaveRecord r;
  REQUIRE(decodeSaveRecord(both.files[kSlot0], "mini", "solo", r));
  CHECK(r.sequence == 3);
}

TEST_CASE("slots changed behind the game's back are never written over") {
  // What the game loaded or last saved is no longer what the slots hold: a
  // different card with the same adventure and role, a restored backup, or
  // another copy of the game saving to the same folder. This game's next
  // save would go to slot 0 with sequence 3.
  using Files = std::map<std::string, std::string>;
  struct Case {
    const char* name;
    std::function<Files(const Files&)> change;
  };
  const Case cases[] = {
      {"another card, its newest record in the slot this game would write",
       [](const Files&) {
         return Files{{kSlot0, encodeSaveRecord(9, "mini", "solo", stepState(70))},
                      {kSlot1, encodeSaveRecord(8, "mini", "solo", stepState(71))}};
       }},
      {"another card, a newer record where this game's newest was, an older one in the other slot",
       [](const Files&) {
         return Files{{kSlot0, encodeSaveRecord(1, "mini", "solo", stepState(70))},
                      {kSlot1, encodeSaveRecord(5, "mini", "solo", stepState(71))}};
       }},
      {"another copy of the game: the same sequence in the other slot",
       [](const Files& mine) {
         return Files{{kSlot0, encodeSaveRecord(2, "mini", "solo", stepState(70))}, {kSlot1, mine.at(kSlot1)}};
       }},
      {"another card, its newest record in the other slot",
       [](const Files&) {
         return Files{{kSlot0, encodeSaveRecord(4, "mini", "solo", stepState(70))},
                      {kSlot1, encodeSaveRecord(9, "mini", "solo", stepState(71))}};
       }},
      {"a backup from before the last save, restored",
       [](const Files& mine) { return Files{{kSlot0, mine.at(kSlot0)}}; }},
      {"another copy of the game saved meanwhile",
       [](const Files& mine) {
         return Files{{kSlot0, encodeSaveRecord(3, "mini", "solo", stepState(70))}, {kSlot1, mine.at(kSlot1)}};
       }},
  };
  for (const Case& c : cases) {
    CAPTURE(c.name);
    MemoryStorage card = twoSaves();
    SaveSlots slots(card);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    const Files other = c.change(card.files);
    card.files = other;
    CHECK_FALSE(slots.save(stepState(3)));
    CHECK(card.files == other);
  }
}

TEST_CASE("this game's own save that landed but wasn't confirmed doesn't count as a change") {
  struct Case {
    const char* name;
    FaultyStorage::WriteFault fault;  // onWrite filled in below
    bool readBackFails;
  };
  const Case cases[] = {
      {"the write landed but reported failure", {0, 100000, false, false, false}, false},
      {"the write landed but its read-back failed", {-1, 0, false, false, false}, true},
  };
  for (const Case& c : cases) {
    CAPTURE(c.name);
    MemoryStorage card;
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    slots.open("mini", "solo", loaded);
    REQUIRE(slots.save(stepState(1)));  // slot 0
    storage.fault = c.fault;
    if (c.fault.onWrite == 0) {
      storage.fault.onWrite = storage.writes + 1;
    }
    if (c.readBackFails) {
      // Only the read-back after the write: the check before it reads fine.
      storage.readFilter = [&storage](const std::string& p, const ReadResult& d) {
        return p == kSlot1 && storage.writes == 2 ? statusRead(ReadResult::Status::Failed) : d;
      };
    }
    CHECK_FALSE(slots.save(stepState(2)));
    storage.readFilter = nullptr;
    SaveRecord landed;
    REQUIRE(decodeSaveRecord(card.files[kSlot1], "mini", "solo", landed));  // it is there all the same
    CHECK(slots.save(stepState(3)));  // the same slot again, over the game's own record
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(3)));
  }
}

TEST_CASE("a refused save says the slots changed; opened again, they load what they hold") {
  MemoryStorage card = twoSaves();
  SaveSlots slots(card);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
  card.files[kSlot1] = encodeSaveRecord(2, "mini", "solo", stepState(70));  // the newest, replaced
  const auto other = card.files;
  CHECK_FALSE(slots.save(stepState(3)));
  CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
  CHECK(card.files == other);
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(70)));
  CHECK(slots.save(stepState(3)));
}

TEST_CASE("a confirmed restart over slots that changed writes over them, and saving resumes (P3)") {
  // Review round 5, P3: the player's Restart is consent to discard this
  // role's progress on this card, whatever the slots hold; it was refused
  // as a change, so a fixed-role build had no way back to saving.
  for (const bool refusedRead : {false, true}) {
    CAPTURE(refusedRead);
    MemoryStorage card = twoSaves();
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    if (refusedRead) {
      storage.readFilter = [](const std::string& p, const ReadResult& d) {
        return p == kSlot0 ? statusRead(ReadResult::Status::Failed) : d;
      };
      CHECK_FALSE(slots.save(stepState(3)));
      CHECK(slots.lastFailure() == SaveSlots::Failure::Storage);
      storage.readFilter = nullptr;
    } else {
      card.files[kSlot1] = encodeSaveRecord(9, "mini", "solo", stepState(70));
      CHECK_FALSE(slots.save(stepState(3)));
      CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
    }
    CHECK(slots.restart(stepState(0)).done);
    CHECK(slots.save(stepState(4)));
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(4)));
  }
}

TEST_CASE("with no record known, a record that appeared is never written over") {
  MemoryStorage card;
  SaveSlots slots(card);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Nothing);
  for (const std::string& path : {kSlot0, kSlot1}) {
    CAPTURE(path);
    card.files.clear();
    card.files[path] = encodeSaveRecord(5, "mini", "solo", stepState(70));  // another card's progress
    const auto other = card.files;
    CHECK_FALSE(slots.save(stepState(1)));
    CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
    CHECK(card.files == other);
  }
  // Records that aren't this role's progress hold nothing to keep.
  card.files.clear();
  card.files[kSlot0] = "garbage";
  card.files[kSlot1] = encodeSaveRecord(5, "mini", "other", stepState(70));
  CHECK(slots.save(stepState(1)));
}

TEST_CASE("a slot that can't be read before a save is written only if the player agreed to replace it") {
  MemoryStorage card = twoSaves();  // slot 1 newest
  FaultyStorage storage(card);
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
  for (const std::string& failing : {kSlot1, kSlot0}) {
    // The newest record can't be read: nothing tells this card from another.
    // The other slot can't be read: it was read at open, but may have been
    // written since (see the next test).
    CAPTURE(failing);
    storage.readFilter = [failing](const std::string& p, const ReadResult& d) {
      return p == failing ? statusRead(ReadResult::Status::Failed) : d;
    };
    const int writes = storage.writes;
    CHECK_FALSE(slots.save(stepState(3)));
    CHECK(slots.lastFailure() == SaveSlots::Failure::Storage);
    CHECK(storage.writes == writes);
  }
  // With no record known, a slot that can't be read could be anything.
  MemoryStorage empty;
  FaultyStorage fresh(empty);
  SaveSlots none(fresh);
  REQUIRE(none.open("mini", "solo", loaded) == SaveSlots::Found::Nothing);
  empty.files[kSlot1] = "unreadable";
  fresh.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;
  };
  CHECK_FALSE(none.save(stepState(1)));
  CHECK(none.lastFailure() == SaveSlots::Failure::Storage);
  CHECK(fresh.writes == 0);
  // The player agreed to replace slot 1 (Use the save that can still be read):
  // it is written while it can't be read, until a save replaces it.
  // Slot 1 can't be read until it holds stepState(5).
  const std::string five = encodeSaveRecord(2, "mini", "solo", stepState(5));
  FaultyStorage agreed(card);
  agreed.readFilter = [&card, five](const std::string& p, const ReadResult& d) {
    return p == kSlot1 && card.files[kSlot1] != five ? statusRead(ReadResult::Status::Failed) : d;
  };
  SaveSlots consented(agreed);
  REQUIRE(consented.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  const SaveSlots::Consent toReplace = consented.consent();
  REQUIRE(consented.open("mini", "solo", loaded, &toReplace) == SaveSlots::Found::Record);
  agreed.fault = {agreed.writes + 1, 10, false, false, false};
  CHECK_FALSE(consented.save(stepState(4)));  // torn: slot 1 is still the one to replace
  CHECK(consented.save(stepState(5)));
  // Once replaced, slot 1 holds the newest record, and must read as such.
  agreed.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;
  };
  CHECK_FALSE(consented.save(stepState(6)));
  CHECK(consented.lastFailure() == SaveSlots::Failure::Storage);
}

TEST_CASE("a newer save from another copy of the game, then unreadable, is never written over") {
  // Found by the model test (seed 15): the other slot was read at open, so
  // a read failure there was taken as harmless. But another copy of the game
  // had saved there since, and this game had even refused to save over it.
  for (const bool seenFirst : {true, false}) {
    CAPTURE(seenFirst);
    MemoryStorage card = twoSaves();  // this game: slot 1 newest, sequence 2
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
    card.files[kSlot0] = encodeSaveRecord(3, "mini", "solo", stepState(70));  // the other copy
    const auto other = card.files;
    if (seenFirst) {
      CHECK_FALSE(slots.save(stepState(3)));
      CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
    }
    storage.readFilter = [](const std::string& p, const ReadResult& d) {
      return p == kSlot0 ? statusRead(ReadResult::Status::Failed) : d;
    };
    CHECK_FALSE(slots.save(stepState(4)));
    CHECK(card.files == other);
  }
}

TEST_CASE("this game's own write that landed stays its own after later writes that didn't land") {
  // Review round 5, P2 (the reviewer's PROBE A): only the last write was
  // remembered, so a write refused before it reached the card made the
  // earlier one that had landed look like someone else's.
  MemoryStorage card;
  FaultyStorage storage(card);
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Nothing);
  REQUIRE(slots.save(stepState(1)));  // slot 0
  storage.fault = {storage.writes + 1, 100000, false, false, false};  // lands, reports failure
  CHECK_FALSE(slots.save(stepState(2)));
  REQUIRE(sameStateIn(card, kSlot1, stepState(2)));
  storage.failAllWrites = true;  // refused before touching the card
  CHECK_FALSE(slots.save(stepState(3)));
  CHECK_FALSE(slots.save(stepState(4)));
  storage.failAllWrites = false;
  CHECK(slots.save(stepState(5)));
  REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(5)));
}

TEST_CASE("only so many of its own writes are remembered: beyond that, the check is stricter, never looser") {
  MemoryStorage card;
  FaultyStorage storage(card);
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Nothing);
  REQUIRE(slots.save(stepState(1)));
  storage.fault = {storage.writes + 1, 100000, false, false, false};
  CHECK_FALSE(slots.save(stepState(2)));  // landed, unverified
  storage.failAllWrites = true;
  for (int i = 0; i < 8; ++i) {
    CHECK_FALSE(slots.save(stepState(10 + i)));  // eight more, none reaching the card
  }
  storage.failAllWrites = false;
  // The record that landed is no longer known as this game's: refused.
  CHECK_FALSE(slots.save(stepState(30)));
  CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
  CHECK(sameStateIn(card, kSlot1, stepState(2)));
}

TEST_CASE("consent covers the slot and the record it named: any difference by the time it's given, and it's void") {
  // Review round 5, P1: the agreement was applied to whichever slot failed
  // at the later open, so a flaky card or another card could have its
  // newer slot replaced, unnamed.
  MemoryStorage card = twoSaves();  // slot 1 newest
  FaultyStorage storage(card);
  std::string failing = kSlot1;
  storage.readFilter = [&failing](const std::string& p, const ReadResult& d) {
    return p == failing ? statusRead(ReadResult::Status::Failed) : d;
  };
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  const SaveSlots::Consent agreed = slots.consent();
  REQUIRE(agreed.slot == 1);
  const auto before = card.files;

  SUBCASE("the other slot fails instead") {
    failing = kSlot0;
    loaded.scene = "untouched";
    CHECK(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Unavailable);
    CHECK(loaded.scene == "untouched");
    CHECK(slots.consent().slot == 0);  // what the player would be asked now
  }
  SUBCASE("the readable record is another one") {
    card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", stepState(70));
    CHECK(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Unavailable);
    CHECK(slots.consent().readable == card.files[kSlot0]);
  }
  SUBCASE("both fail") {
    storage.readFilter = [](const std::string&, const ReadResult&) { return statusRead(ReadResult::Status::Failed); };
    CHECK(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Unavailable);
    CHECK_FALSE(slots.hasReadableRecord());
  }
  SUBCASE("nothing fails any more: opened as usual, the newest loads") {
    failing.clear();
    REQUIRE(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(2)));
    CHECK(slots.save(stepState(3)));
    CHECK(sameStateIn(card, kSlot0, stepState(3)));  // over the older slot, as usual
  }
  if (!failing.empty()) {
    CHECK_FALSE(slots.save(stepState(3)));
    CHECK(card.files.size() == before.size());
    CHECK(card.files.at(kSlot1) == before.at(kSlot1));
  }
}

TEST_CASE("the slot the player agreed to replace is replaced, even if it reads again first") {
  // Review round 5, U4: a flaky or reseated slot that read again holding
  // its old, newer record made every save afterwards a "change".
  MemoryStorage card = twoSaves();  // slot 1 newest, stepState(2)
  FaultyStorage storage(card);
  storage.readFilter = [](const std::string& p, const ReadResult& d) {
    return p == kSlot1 ? statusRead(ReadResult::Status::Failed) : d;
  };
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  const SaveSlots::Consent agreed = slots.consent();
  REQUIRE(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Record);
  REQUIRE(sameState(loaded, stepState(1)));
  storage.readFilter = nullptr;  // slot 1 reads again, still holding stepState(2)
  CHECK(slots.save(stepState(3)));
  CHECK(sameStateIn(card, kSlot1, stepState(3)));
  // A different card is still caught by the newest record.
  card.files[kSlot1] = encodeSaveRecord(9, "mini", "solo", stepState(70));
  card.files[kSlot0] = encodeSaveRecord(8, "mini", "solo", stepState(71));
  CHECK_FALSE(slots.save(stepState(4)));
  CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
}

TEST_CASE("a fresh start a failed restart left in the other slot is never left to outrank a later save") {
  // Found by the model test (review round 5, seed 127): with no record known, a
  // restart wrote slot 0 (sequence 1) and its write to slot 1 (sequence 2)
  // landed but couldn't be read back. The next save went to slot 0 with
  // sequence 1, "verified", while slot 1's fresh start outranked it.
  MemoryStorage card;
  FaultyStorage storage(card);
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Nothing);
  int slot1Reads = 0;
  storage.readFilter = [&slot1Reads](const std::string& p, const ReadResult& d) {
    return p == kSlot1 && ++slot1Reads == 2 ? statusRead(ReadResult::Status::Failed) : d;  // its read-back
  };
  const SaveSlots::Restarted r = slots.restart(stepState(0));
  REQUIRE_FALSE(r.done);
  REQUIRE(r.freshLeft);
  const bool saved = slots.save(stepState(1));
  REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
  if (saved) {
    CHECK(sameState(loaded, stepState(1)));  // a save reported done is what loads
  }
  CHECK_FALSE(saved);  // refused: slot 1 would outrank it
  // A confirmed restart gets out of it.
  CHECK(slots.restart(stepState(0)).done);
  CHECK(slots.save(stepState(2)));
  REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(2)));
}

TEST_CASE("equal sequences in both slots don't block saving: the one open() didn't load is behind") {
  // Found by the model test's liveness check (round 5, seed 1347): two
  // restarts that each failed part-way left a fresh state numbered 1 in
  // each slot. open() loads slot 0 on a tie, so slot 1 is behind it.
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(1, "mini", "solo", stepState(70));
  card.files[kSlot1] = encodeSaveRecord(1, "mini", "solo", stepState(71));
  SaveSlots slots(card);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
  REQUIRE(sameState(loaded, stepState(70)));
  CHECK(slots.save(stepState(3)));
  REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(3)));
}

TEST_CASE("an oversized file in the slot a save replaces is kept: the save is refused as a change") {
  // Superseded 2026-12-13 (ADR-0004 amendment): oversized files were
  // overwritable (review round 4, R1; round 5, P6). Now one may be a later
  // version's record, so the check before a save keeps it, as open() does,
  // and says the slots changed rather than blaming the card.
  MemoryStorage card = twoSaves();  // slot 1 newest: the next save replaces slot 0
  SaveSlots slots(card);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
  card.files[kSlot0] = std::string(kMaxSaveRecordBytes + 1, 'x');
  const auto before = card.files;
  CHECK_FALSE(slots.save(stepState(3)));
  CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
  CHECK(card.files == before);
  CHECK(reopen(card, loaded) == SaveSlots::Found::Unavailable);
}

TEST_CASE("after a restart, the slot the player had agreed to replace is checked like any other") {
  MemoryStorage card = twoSaves();  // slot 1 newest
  const std::string old1 = card.files[kSlot1];
  FaultyStorage storage(card);
  storage.readFilter = [&card, old1](const std::string& p, const ReadResult& d) {
    return p == kSlot1 && card.files[kSlot1] == old1 ? statusRead(ReadResult::Status::Failed) : d;
  };
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Unavailable);
  const SaveSlots::Consent agreed = slots.consent();
  REQUIRE(slots.open("mini", "solo", loaded, &agreed) == SaveSlots::Found::Record);
  // The restart writes slot 1 first; the write to slot 0, the readable
  // newest, is refused: done, with the fresh state in slot 1 the newest.
  storage.fault = {storage.writes + 2, 0, true, false, false};
  REQUIRE(slots.restart(stepState(0)).done);
  // Another card goes in: slot 1, now the newest, must match again.
  card.files[kSlot1] = encodeSaveRecord(9, "mini", "solo", stepState(70));
  const auto other = card.files;
  CHECK_FALSE(slots.save(stepState(3)));
  CHECK(slots.lastFailure() == SaveSlots::Failure::Changed);
  CHECK(card.files == other);
}


TEST_CASE("retries of the same save don't push the game's own earlier write out of memory") {
  // Review round 5 re-check, Q1 (the reviewer's PROBE G1): a write landed
  // but reported failure; then the same state was retried, refused each
  // time, until the ring of remembered writes held only copies of it, and
  // the landed one was taken for someone else's.
  for (const int retries : {7, 8, 20}) {
    CAPTURE(retries);
    MemoryStorage card;
    FaultyStorage storage(card);
    SaveSlots slots(storage);
    PortableState loaded;
    REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Nothing);
    REQUIRE(slots.save(stepState(1)));  // slot 0
    storage.fault = {storage.writes + 1, 100000, false, false, false};  // lands, reports failure
    CHECK_FALSE(slots.save(stepState(2)));
    storage.failAllWrites = true;
    for (int i = 0; i < retries; ++i) {
      CHECK_FALSE(slots.save(stepState(3)));  // the same record each time, refused
    }
    storage.failAllWrites = false;
    CHECK(slots.save(stepState(3)));
    REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
    CHECK(sameState(loaded, stepState(3)));
  }
}

TEST_CASE("a restart over a tie keeps the record open() loads: slot 0, written last") {
  // Review round 5 re-check, Q3 (PROBE G6): with equal sequences, open()
  // loads slot 0, so slot 0 is the save that can still be read and must be
  // written last. Its first write, to slot 1, tears: not done, and slot 0
  // still loads.
  MemoryStorage card;
  card.files[kSlot0] = encodeSaveRecord(5, "mini", "solo", stepState(70));
  card.files[kSlot1] = encodeSaveRecord(5, "mini", "solo", stepState(71));
  FaultyStorage storage(card);
  SaveSlots slots(storage);
  PortableState loaded;
  REQUIRE(slots.open("mini", "solo", loaded) == SaveSlots::Found::Record);
  REQUIRE(sameState(loaded, stepState(70)));
  storage.fault = {storage.writes + 1, 20, false, false, false};  // the first write tears
  const SaveSlots::Restarted r = slots.restart(stepState(0));
  CHECK_FALSE(r.done);
  CHECK(r.kept);
  REQUIRE(reopen(card, loaded) == SaveSlots::Found::Record);
  CHECK(sameState(loaded, stepState(70)));
}

TEST_CASE("the worst-case record sizes the validator relies on are the encoder's") {
  // tests/data/save-record-sizes.txt: for each state, the bytes a record of it
  // takes at the largest sequence the encoder writes. The validator checks its
  // own size rule against the same file, so both follow this encoder.
  std::FILE* f = std::fopen(TANDEM_ENGINE_TEST_DATA "/save-record-sizes.txt", "rb");
  REQUIRE(f != nullptr);
  std::string text;
  char buffer[4096];
  for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) {
    text.append(buffer, n);
  }
  std::fclose(f);
  auto split = [](const std::string& s, char sep) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
      if (i == s.size() || s[i] == sep) {
        out.push_back(s.substr(start, i - start));
        start = i + 1;
      }
    }
    return out;
  };
  int checked = 0;
  bool sawLimit = false;
  for (const std::string& line : split(text, '\n')) {
    if (line.empty() || line[0] == '#') {
      continue;
    }
    const std::vector<std::string> field = split(line, ' ');
    REQUIRE(field.size() == 6);
    PortableState state;
    state.scene = field[3];
    if (field[4] != "-") {
      state.flags = split(field[4], ',');
    }
    if (field[5] != "-") {
      state.items = split(field[5], ',');
    }
    CAPTURE(line.substr(0, 60));
    const std::string record = encodeSaveRecord(UINT64_MAX, field[1], field[2], state);
    CHECK(record.size() == std::stoul(field[0]));
    sawLimit = sawLimit || record.size() == kMaxSaveRecordBytes;
    ++checked;
  }
  CHECK(checked >= 7);
  CHECK(sawLimit);  // the file covers the limit itself
}

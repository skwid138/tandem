// A seeded, stateful check of the save slots against a small model (review
// rounds 4 and 5). Each run plays a random sequence of saves; refused, torn,
// lying and unconfirmed writes; read failures; a card pulled and remounted;
// device restarts; confirmed restarts; "use the save that can still be read",
// with the card changing between the confirmation and the consent; card
// swaps; another copy of the game saving; and switching between two
// adventures, on two cards. After every step it checks these invariants:
//
//   I1  A verified save is never silently replaced by older progress: an
//       open without the player's consent never loads a record this game
//       has moved past (superseded by a later verified save, or seen as the
//       older slot when it opened them).
//   I2  A slot that may hold progress this game doesn't know about is never
//       written without the player's consent. The consent to play on from a
//       readable save covers only the slot its confirmation named, and only
//       if the readable record is still the one it named.
//   I3  A restart reported done never lets discarded progress come back: it
//       counts as moving past everything on the card, so I1 covers it.
//   I4  Progress never crosses identities: writes go only to the open
//       adventure and role, and every load is of the one asked for.
//   I5  A file a newer version of the game wrote (a later format's record,
//       or one over the size limit) is never written over without the
//       player's consent, and no open loads a record while one is in either
//       slot (ADR-0004, amendment of 2026-12-13).
//
// and two liveness checks, so a save() that never writes can't pass:
//
//   L1  With the slots open, every read clean, nothing but this game's own
//       saves having written them since they were opened or a save
//       verified (no other writer, no card swap, no restart that failed
//       part-way), and fewer than eight writes since, a save whose writes
//       all land succeeds. Earlier saves that failed, tore or lied don't
//       excuse it.
//   L2  A restart reported done leaves the fresh state as what loads next.
//
// Every record carries a unique label in its scene, so the model can tell
// whose progress a slot holds. Runs are deterministic (std::mt19937 with the
// output taken by %); a failure prints the seed and the steps. Any
// counterexample becomes a named test in test_save.cpp or test_recovery.cpp.
// This is a model of the slot logic, not of an SD card [HW].

#include <doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>

#include "save.hpp"
#include "support.hpp"

using namespace tandem;
using namespace tandem::detail;
using tandem::test::MemoryStorage;
using tandem::test::statusRead;

namespace {

struct Identity {
  const char* adventure;
  const char* role;
  char tag;  // first letter of its labels
};
const Identity kIds[2] = {{"mini", "solo", 'x'}, {"other", "solo", 'y'}};

// The label in `slot` of `id` on `card`, or "" if it holds no valid record.
std::string labelIn(const MemoryStorage& card, const Identity& id, int slot, std::uint64_t* sequence = nullptr) {
  const auto it = card.files.find(slotPath(id.adventure, id.role, slot));
  SaveRecord r;
  if (it == card.files.end() || !decodeSaveRecord(it->second, id.adventure, id.role, r)) {
    return "";
  }
  if (sequence != nullptr) {
    *sequence = r.sequence;
  }
  return r.state.scene;
}

class Model {
 public:
  explicit Model(std::uint32_t seed) : rng_(seed), seed_(seed) {}

  // Plays `steps` random steps; false (after reporting) on a broken invariant.
  bool run(int steps) {
    restart();
    for (int i = 0; i < steps && ok_; ++i) {
      step();
      probe();
    }
    return ok_;
  }

 private:
  // ---- the storage the slots see: the card in the bay, with faults ---------

  class Bay : public Storage {
   public:
    explicit Bay(Model& m) : m_(m) {}

    ReadResult read(const std::string& path, std::size_t maxBytes) override {
      const int card = m_.inBay_;
      const bool fails =
          m_.pulled_ || m_.failing_[card].count(path) != 0 || m_.failNextRead_[card].erase(path) != 0;
      m_.lastReadFailed_[path] = fails;
      return fails ? statusRead(ReadResult::Status::Failed) : m_.cards_[card].read(path, maxBytes);
    }

    bool write(const std::string& path, const std::string& data) override {
      if (m_.pulled_) {
        ++faults;
        return false;
      }
      ++writes;
      m_.checkWrite(path, data);
      const int card = m_.inBay_;
      MemoryStorage& medium = m_.cards_[card];
      bool ok = true;
      switch (m_.rng_() % 16) {
        case 0:  // refused: nothing changes
          ++faults;
          return false;
        case 1:  // torn
          medium.files[path] = data.substr(0, m_.rng_() % data.size());
          ok = false;
          break;
        case 2:  // torn, but reported done (caught by the read-back)
          medium.files[path] = data.substr(0, m_.rng_() % data.size());
          break;
        case 3:  // landed, but reported failed
          medium.files[path] = data;
          ok = false;
          break;
        case 4:  // landed; its read-back fails
          medium.files[path] = data;
          m_.failNextRead_[card].insert(path);
          break;
        default:
          medium.files[path] = data;
          // A rewritten file reads again, unless the fault is in the card.
          if (m_.sticky_[card].count(path) == 0) {
            m_.failing_[card].erase(path);
          }
          return true;
      }
      ++faults;
      if (m_.sticky_[card].count(path) == 0) {
        m_.failing_[card].erase(path);  // its bytes changed
      }
      return ok;
    }

    int writes = 0;  // issued
    int faults = 0;  // injected
   private:
    Model& m_;
  };

  // ---- the model ---------------------------------------------------------------

  void fail(const std::string& what) {
    if (ok_) {
      FAIL_CHECK("seed " << seed_ << ": " << what << "\nsteps:" << trace_);
    }
    ok_ = false;
  }

  std::string newLabel(char who) {
    return std::string(1, kIds[id_].tag) + "_" + who + std::to_string(++labels_);
  }

  PortableState stateOf(const std::string& label) {
    PortableState s;
    s.scene = label;
    return s;
  }

  std::string path(int slot) const { return slotPath(kIds[id_].adventure, kIds[id_].role, slot); }

  // I2 and I4, at each write the slots make.
  void checkWrite(const std::string& p, const std::string& data) {
    const Identity& id = kIds[id_];
    if (p != path(0) && p != path(1)) {
      fail("I4: a write to " + p + ", not the open identity's slots");
      return;
    }
    SaveRecord written;
    if (!decodeSaveRecord(data, id.adventure, id.role, written)) {
      fail("I4: a write that isn't a record of the open identity");
      return;
    }
    ownSinceMark_.insert(written.state.scene);
    writtenOn_[inBay_][id_].insert(written.state.scene);
    const std::string newer = newerFileIn(inBay_, p);
    if (!newer.empty() && replaceable_.count(p) == 0 && consented_.count(newer) == 0) {
      fail("I5: " + p + " held " + newer + ", a newer version's file, and it was written over");
      return;
    }
    const auto it = cards_[inBay_].files.find(p);
    SaveRecord there;
    if (it == cards_[inBay_].files.end() || !decodeSaveRecord(it->second, id.adventure, id.role, there)) {
      return;  // holds no progress
    }
    const std::string& l = there.state.scene;
    if (replaceable_.count(p) != 0) {
      return;  // the slot the player agreed to replace, whatever it holds now
    }
    // A restart writes one state to both slots: a copy still in the other
    // slot loses nothing.
    const bool copyKept = labelIn(cards_[inBay_], id, p == path(0) ? 1 : 0) == l;
    if (dead_.count(l) == 0 && consented_.count(l) == 0 && ownSinceMark_.count(l) == 0 && !copyKept) {
      fail("I2: " + p + " held " + l + ", which this game doesn't know as older, and it was written over");
    }
  }

  // I1 and I4 for an open without consent: the session's or a probe's.
  void checkLoad(SaveSlots::Found found, const PortableState& loaded, int card, int id, const char* who) {
    for (int slot = 0; slot < 2 && found == SaveSlots::Found::Record; ++slot) {
      const std::string p = slotPath(kIds[id].adventure, kIds[id].role, slot);
      if (!newerFileIn(card, p).empty()) {
        fail(std::string("I5: ") + who + " loaded " + loaded.scene + " beside a newer version's file in " + p);
        return;
      }
    }
    if (found == SaveSlots::Found::Record) {
      if (loaded.scene.empty() || loaded.scene[0] != kIds[id].tag) {
        fail(std::string("I4: ") + who + " loaded " + loaded.scene + " for identity " + kIds[id].tag);
      } else if (dead_.count(loaded.scene) != 0) {
        fail(std::string("I1: ") + who + " loaded " + loaded.scene + ", progress already moved past");
      }
    } else if (found != SaveSlots::Found::Unavailable &&
               (!labelIn(cards_[card], kIds[id], 0).empty() || !labelIn(cards_[card], kIds[id], 1).empty())) {
      fail(std::string("I1: ") + who + " started fresh beside a valid record");
    }
  }

  // What a fresh device would load from `card` for `id` once reads work.
  std::string loadsNext(int card, int id) {
    SaveSlots slots(cards_[card]);
    PortableState loaded;
    return slots.open(kIds[id].adventure, kIds[id].role, loaded) == SaveSlots::Found::Record ? loaded.scene : "";
  }

  // Every card and identity, read as a fresh device would once reads work.
  void probe() {
    for (int c = 0; c < 2 && ok_; ++c) {
      for (int i = 0; i < 2 && ok_; ++i) {
        SaveSlots slots(cards_[c]);
        PortableState loaded;
        checkLoad(slots.open(kIds[i].adventure, kIds[i].role, loaded), loaded, c, i, "a later start");
      }
    }
  }

  // The slots verified a record, or were opened: this game's own writes and
  // agreements start afresh, as SaveSlots's do.
  void mark() {
    ownSinceMark_.clear();
    replaceable_.clear();
    undisturbed_ = true;
    writesAtMark_ = bay_.writes;
  }

  // Everything on this card for this identity is behind `keep` now.
  void movedPast(const std::string& keep) {
    mark();
    for (const std::string& l : writtenOn_[inBay_][id_]) {
      if (l != keep) {
        dead_.insert(l);
        consented_.erase(l);
      }
    }
  }

  // What the session sees when it opens the slots: both labels, and the
  // older one is behind it.
  void learnOpen(SaveSlots::Found found, const PortableState& loaded) {
    mark();
    if (found == SaveSlots::Found::Unavailable) {
      undisturbed_ = false;  // not open: nothing to expect of a save
      return;
    }
    for (int slot = 0; slot < 2; ++slot) {
      const std::string l = labelIn(cards_[inBay_], kIds[id_], slot);
      if (found == SaveSlots::Found::Record && !l.empty() && l != loaded.scene) {
        dead_.insert(l);
      }
    }
  }

  void open() {
    PortableState loaded;
    const SaveSlots::Found found = slots_->open(kIds[id_].adventure, kIds[id_].role, loaded);
    trace_ += " open=" + std::to_string(static_cast<int>(found));
    checkLoad(found, loaded, inBay_, id_, "the game");
    learnOpen(found, loaded);
  }

  // "Use the save that can still be read": the confirmation names the slot that
  // can't be read and the record that can; sometimes the card changes
  // before the player confirms.
  void playReadable() {
    if (isOpen() || !slots_->hasReadableRecord()) {
      return;
    }
    const SaveSlots::Consent agreed = slots_->consent();
    const std::string named = path(agreed.slot);
    trace_ += " confirm:" + std::to_string(agreed.slot);
    switch (rng_() % 6) {
      case 0:
        inBay_ = 1 - inBay_;
        trace_ += " swap";
        break;
      case 1:
        failing_[inBay_].clear();
        failing_[inBay_].insert(path(1 - agreed.slot));  // the other slot fails instead
        trace_ += " flip";
        break;
      case 2:
        external(inBay_, id_);
        break;
      default:
        break;
    }
    PortableState loaded;
    const SaveSlots::Found found = slots_->open(kIds[id_].adventure, kIds[id_].role, loaded, &agreed);
    trace_ += " consent-open=" + std::to_string(static_cast<int>(found));
    if (found != SaveSlots::Found::Record || !lastReadFailed_[named]) {
      // Nothing failed any more (an ordinary open), or it was refused.
      checkLoad(found, loaded, inBay_, id_, "the game");
      learnOpen(found, loaded);
      return;
    }
    // The agreement was applied: only as it was named.
    const std::string other = path(1 - agreed.slot);
    const auto it = cards_[inBay_].files.find(other);
    if (lastReadFailed_[other] || it == cards_[inBay_].files.end() || it->second != agreed.readable) {
      fail("I2: the consent was applied to slots it didn't name");
      return;
    }
    mark();
    undisturbed_ = false;  // the named slot may stay unreadable: saves can't verify
    replaceable_.insert(named);
    dead_.erase(loaded.scene);
    const std::string l = labelIn(cards_[inBay_], kIds[id_], agreed.slot);
    if (!l.empty()) {
      consented_.insert(l);
    }
  }

  void restart() {
    slots_.reset(new SaveSlots(bay_));
    open();
  }

  // Only reads that fail now matter for L1: a pulled card that was
  // remounted, or a slot that reads again, changes nothing on the card.
  bool cleanReads() const {
    for (int slot = 0; slot < 2; ++slot) {
      const std::string p = path(slot);
      if (failing_[inBay_].count(p) != 0 || failNextRead_[inBay_].count(p) != 0) {
        return false;
      }
    }
    return !pulled_;
  }

  void step() {
    const auto pick = static_cast<unsigned>(rng_() % 100);
    if (pick < 34) {  // play: a state change, saved
      const std::string l = newLabel('s');
      trace_ += " save:" + l;
      const bool expected = isOpen() && undisturbed_ && cleanReads() && bay_.writes - writesAtMark_ < 7;
      const int faults = bay_.faults;
      const bool saved = slots_->save(stateOf(l));
      trace_ += saved ? "+" : "-";
      if (saved) {
        movedPast(l);
      } else if (expected && bay_.faults == faults) {
        fail("L1: a save on slots nothing else had written, with every read and write clean, failed");
      }
    } else if (pick < 42) {  // a slot's read fails, maybe for good
      const int slot = static_cast<int>(rng_() % 2);
      failing_[inBay_].insert(path(slot));
      if (rng_() % 3 == 0) {
        sticky_[inBay_].insert(path(slot));
      }
      trace_ += " fail-read:" + std::to_string(slot) + (sticky_[inBay_].count(path(slot)) != 0 ? "!" : "");
    } else if (pick < 47) {  // the card reads again
      failing_[inBay_].clear();
      sticky_[inBay_].clear();
      trace_ += " reads-ok";
    } else if (pick < 50) {
      pulled_ = true;
      trace_ += " pull";
    } else if (pick < 55) {  // a refresh remounts it
      pulled_ = false;
      trace_ += " refresh";
    } else if (pick < 63) {  // switched off and on, or the slots opened again
      trace_ += " restart";
      if (rng_() % 2 == 0) {
        restart();
      } else {
        open();
      }
    } else if (pick < 74) {  // Restart this role, from a scene or from an error
      const std::string l = newLabel('r');
      // The player agreed to lose whatever the slots hold. If the restart
      // isn't done, the screen says so and what is left; what loads next is
      // whatever the slots still hold, which may be progress this game had
      // moved past, so none of it counts against I1 any more.
      for (int slot = 0; slot < 2; ++slot) {
        const std::string there = labelIn(cards_[inBay_], kIds[id_], slot);
        if (!there.empty()) {
          consented_.insert(there);
          dead_.erase(there);
        }
        const std::string newer = newerFileIn(inBay_, path(slot));
        if (!newer.empty()) {
          consented_.insert(newer);
        }
      }
      trace_ += " restart-role:" + l;
      const SaveSlots::Restarted r = slots_->restart(stateOf(l));
      trace_ += r.done ? "+" : "-";
      if (!r.done) {
        undisturbed_ = false;  // it may have changed the newest slot: saves may be refused as a change
      }
      if (r.done) {
        movedPast(l);
        if (loadsNext(inBay_, id_) != l) {
          fail("L2: a restart reported done, yet the next start loads " + loadsNext(inBay_, id_));
        }
      }
    } else if (pick < 80) {
      playReadable();
    } else if (pick < 84) {  // another card goes in
      inBay_ = 1 - inBay_;
      undisturbed_ = false;
      trace_ += " swap";
    } else if (pick < 91) {  // another copy of the game saves, on either card
      external(static_cast<int>(rng_() % 2), static_cast<int>(rng_() % 2));
    } else if (pick < 95) {  // the other adventure
      id_ = 1 - id_;
      trace_ += " identity:" + std::string(1, kIds[id_].tag);
      open();
    }
    // else: nothing happens (looking around)
  }

  // A save by someone else, as this engine would make it: the slot that
  // doesn't hold the newest record, one higher; sometimes torn.
  void external(int card, int id) {
    const Identity& who = kIds[id];
    std::uint64_t s0 = 0;
    std::uint64_t s1 = 0;
    const bool has0 = !labelIn(cards_[card], who, 0, &s0).empty();
    const bool has1 = !labelIn(cards_[card], who, 1, &s1).empty();
    const int target = !has0 && !has1 ? 0 : (has1 && (!has0 || s1 > s0)) ? 0 : 1;
    const std::uint64_t next = std::max(has0 ? s0 : 0, has1 ? s1 : 0) + 1;
    const std::string l = std::string(1, who.tag) + "_e" + std::to_string(++labels_);
    std::string record = encodeSaveRecord(next, who.adventure, who.role, stateOf(l));
    // Sometimes a newer version of the game: a later format's record (the
    // same lines under "tandem-save 2", resealed), or one over the limit.
    const auto version = static_cast<unsigned>(rng_() % 6);
    if (version == 0) {
      std::string body = record.substr(0, record.rfind("crc "));
      body.replace(0, 13, "tandem-save 2");
      char hex[9];
      std::snprintf(hex, sizeof hex, "%08x", static_cast<unsigned>(crc32(body)));
      record = body + "crc " + hex + "\n";
    } else if (version == 1) {
      record = "tandem-save 2\n" + l + "\n" + std::string(kMaxSaveRecordBytes, 'x') + "\n";
    } else if (rng_() % 8 == 0) {
      record = record.substr(0, rng_() % record.size());
    }
    const std::string targetPath = slotPath(who.adventure, who.role, target);
    cards_[card].files[targetPath] = record;
    if (version <= 1) {
      newer_[card][targetPath] = NewerFile{record, l};
    }
    writtenOn_[card][id].insert(l);
    if (card == inBay_ && id == id_) {
      undisturbed_ = false;
    }
    trace_ += " external:" + std::string(1, "AB"[card]) + l;
  }

  bool isOpen() const { return slots_->isFor(kIds[id_].adventure, kIds[id_].role); }

  // The label of the newer version's file still in `p` on `card`, or "".
  std::string newerFileIn(int card, const std::string& p) const {
    const auto it = newer_[card].find(p);
    const auto file = cards_[card].files.find(p);
    return it != newer_[card].end() && file != cards_[card].files.end() && file->second == it->second.bytes
               ? it->second.label
               : "";
  }

  std::mt19937 rng_;
  std::uint32_t seed_;
  bool ok_ = true;
  std::string trace_;
  int labels_ = 0;

  MemoryStorage cards_[2];
  int inBay_ = 0;
  bool pulled_ = false;
  std::set<std::string> failing_[2];
  std::set<std::string> sticky_[2];
  std::set<std::string> failNextRead_[2];
  std::map<std::string, bool> lastReadFailed_;  // by path, in the bay
  Bay bay_{*this};
  std::unique_ptr<SaveSlots> slots_;
  int id_ = 0;

  std::set<std::string> ownSinceMark_;  // written by the slots since they were opened or verified
  std::set<std::string> dead_;          // moved past: must never load again
  std::set<std::string> consented_;     // the player agreed to lose
  std::set<std::string> replaceable_;   // the slot the player agreed to replace, by path
  std::set<std::string> writtenOn_[2][2];  // every label written, per card and identity
  struct NewerFile {
    std::string bytes;
    std::string label;
  };
  std::map<std::string, NewerFile> newer_[2];  // a newer version's files, per card, by path
  bool undisturbed_ = false;  // nothing but this game wrote the slots since the mark
  int writesAtMark_ = 0;
};

}  // namespace

TEST_CASE("save slots against a model: random faults, cards and restarts never break the invariants") {
  // 250 seeded runs of 60 steps: about 0.2 s in a plain build, under a
  // second with ASan and UBSan. A deeper search, by hand:
  // TANDEM_MODEL_RUNS=30000 TANDEM_MODEL_STEPS=150 build/engine/tandem_engine_tests -tc='save slots against a model*'
  const char* runs = std::getenv("TANDEM_MODEL_RUNS");
  const char* steps = std::getenv("TANDEM_MODEL_STEPS");
  const std::uint32_t lastSeed = runs != nullptr ? static_cast<std::uint32_t>(std::strtoul(runs, nullptr, 10)) : 250;
  const int length = steps != nullptr ? static_cast<int>(std::strtol(steps, nullptr, 10)) : 60;
  int broken = 0;
  for (std::uint32_t seed = 1; seed <= lastSeed && broken == 0; ++seed) {
    Model model(seed);
    if (!model.run(length)) {
      ++broken;  // reported once, with its steps
    }
  }
  CHECK(broken == 0);
}

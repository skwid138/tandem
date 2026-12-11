// A seeded, stateful check of the save slots against a small model (review
// round 4). Each run plays a random sequence of saves, failed, torn, lying
// and unconfirmed writes, read failures, a card pulled and remounted, device
// restarts, resets, the confirmed restart over unreadable slots, "play from
// the last readable save", card swaps, another copy of the game saving, and
// switching between two adventures, on two cards. After every step it checks
// four invariants:
//
//   I1  A verified save is never silently replaced by older progress: an
//       open without the player's consent never loads a record this game
//       has moved past (superseded by a later verified save, or seen as the
//       older slot when it opened them).
//   I2  A slot that may hold progress this game doesn't know about is never
//       written without the player's consent.
//   I3  A restart reported done never lets discarded progress come back: it
//       counts as moving past everything on the card, so I1 covers it.
//   I4  Progress never crosses identities: writes go only to the open
//       adventure and role, and every load is of the one asked for.
//
// Every record carries a unique label in its scene, so the model can tell
// whose progress a slot holds. Runs are deterministic (std::mt19937 with the
// output taken by %); a failure prints the seed and the steps. Any
// counterexample becomes a named test in test_save.cpp or test_recovery.cpp.
// This is a model of the slot logic, not of an SD card [HW].

#include <doctest.h>

#include <algorithm>
#include <cstdint>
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
      const bool fails =
          m_.pulled_ || m_.failing_[m_.inBay_].count(path) != 0 || m_.failNextRead_.erase(path) != 0;
      m_.lastReadFailed_[path] = fails;
      return fails ? statusRead(ReadResult::Status::Failed) : m_.cards_[m_.inBay_].read(path, maxBytes);
    }

    bool write(const std::string& path, const std::string& data) override {
      if (m_.pulled_) {
        return false;
      }
      m_.checkWrite(path, data);
      MemoryStorage& card = m_.cards_[m_.inBay_];
      // A rewritten file reads again, unless the fault is in the card.
      if (m_.sticky_[m_.inBay_].count(path) == 0) {
        m_.failing_[m_.inBay_].erase(path);
      }
      switch (m_.rng_() % 16) {
        case 0:  // refused: nothing changes
          return false;
        case 1:  // torn
          card.files[path] = data.substr(0, m_.rng_() % data.size());
          return false;
        case 2:  // torn, but reported done (caught by the read-back)
          card.files[path] = data.substr(0, m_.rng_() % data.size());
          return true;
        case 3:  // landed, but reported failed
          card.files[path] = data;
          return false;
        case 4:  // landed; its read-back fails
          card.files[path] = data;
          m_.failNextRead_.insert(path);
          return true;
        default:
          card.files[path] = data;
          return true;
      }
    }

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

  // I2 and I4, at each write the slots make.
  void checkWrite(const std::string& path, const std::string& data) {
    const Identity& id = kIds[id_];
    if (path != slotPath(id.adventure, id.role, 0) && path != slotPath(id.adventure, id.role, 1)) {
      fail("I4: a write to " + path + ", not the open identity's slots");
      return;
    }
    SaveRecord written;
    if (!decodeSaveRecord(data, id.adventure, id.role, written)) {
      fail("I4: a write that isn't a record of the open identity");
      return;
    }
    own_.insert(written.state.scene);
    writtenOn_[inBay_][id_].insert(written.state.scene);
    known_.insert(written.state.scene);
    const auto it = cards_[inBay_].files.find(path);
    SaveRecord there;
    if (it == cards_[inBay_].files.end() || !decodeSaveRecord(it->second, id.adventure, id.role, there)) {
      return;  // holds no progress
    }
    const std::string& l = there.state.scene;
    // The player agreed to replace this slot while it can't be read.
    if (replaceable_.count(path) != 0 && lastReadFailed_[path]) {
      return;
    }
    const bool ownUnverified = own_.count(l) != 0 && verified_.count(l) == 0;
    // A reset writes one state to both slots: a copy still in the other
    // slot loses nothing.
    const int other = path == slotPath(id.adventure, id.role, 0) ? 1 : 0;
    const bool copyKept = labelIn(cards_[inBay_], id, other) == l;
    if (dead_.count(l) == 0 && consented_.count(l) == 0 && !ownUnverified && !copyKept) {
      fail("I2: " + path + " held " + l + ", which this game doesn't know as older, and it was written over");
    }
  }

  // I1 and I4 for an open without consent: the session's or a probe's.
  void checkLoad(SaveSlots::Found found, const PortableState& loaded, int card, int id, const char* who) {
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

  // Everything on this card for this identity is behind `keep` now.
  void movedPast(const std::string& keep) {
    replaceable_.clear();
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
    known_.clear();
    replaceable_.clear();
    if (found == SaveSlots::Found::Unavailable) {
      return;
    }
    for (int slot = 0; slot < 2; ++slot) {
      const std::string l = labelIn(cards_[inBay_], kIds[id_], slot);
      if (!l.empty()) {
        known_.insert(l);
        if (found == SaveSlots::Found::Record && l != loaded.scene) {
          dead_.insert(l);
        }
      }
    }
  }

  void open(bool consent) {
    PortableState loaded;
    const SaveSlots::Consent agreed = slots_->consent();
    const SaveSlots::Found found = slots_->open(kIds[id_].adventure, kIds[id_].role, loaded, consent ? &agreed : nullptr);
    trace_ += consent ? " consent-open=" : " open=";
    trace_ += std::to_string(static_cast<int>(found));
    if (!consent) {
      checkLoad(found, loaded, inBay_, id_, "the game");
      learnOpen(found, loaded);
      return;
    }
    if (found != SaveSlots::Found::Record) {
      return;
    }
    // The player chose to play on from the readable record: whatever the
    // slot that couldn't be read holds may be replaced, while it can't be read.
    known_.clear();
    replaceable_.clear();
    dead_.erase(loaded.scene);
    for (int slot = 0; slot < 2; ++slot) {
      const std::string path = slotPath(kIds[id_].adventure, kIds[id_].role, slot);
      const std::string l = labelIn(cards_[inBay_], kIds[id_], slot);
      if (lastReadFailed_[path]) {
        replaceable_.insert(path);
        if (!l.empty()) {
          consented_.insert(l);
        }
      } else if (!l.empty() && l != loaded.scene) {
        dead_.insert(l);  // read, and older: as in learnOpen()
      }
      if (!l.empty()) {
        known_.insert(l);
      }
    }
  }

  void restart() {
    slots_.reset(new SaveSlots(bay_));
    open(false);
  }

  void step() {
    const unsigned pick = rng_() % 100;
    if (pick < 34) {  // play: a state change, saved
      const std::string l = newLabel('s');
      trace_ += " save:" + l;
      const bool closed = !isOpen();
      const bool saved = slots_->save(stateOf(l));
      trace_ += saved ? "+" : "-";
      if (saved) {
        verified_.insert(l);
        movedPast(l);
      }
      if (closed && own_.count(l) != 0) {
        fail("a save was written while the slots were closed");
      }
    } else if (pick < 42) {  // a slot's read fails, maybe for good
      const int slot = static_cast<int>(rng_() % 2);
      const std::string path = slotPath(kIds[id_].adventure, kIds[id_].role, slot);
      failing_[inBay_].insert(path);
      if (rng_() % 3 == 0) {
        sticky_[inBay_].insert(path);
      }
      trace_ += " fail-read:" + std::to_string(slot) + (sticky_[inBay_].count(path) != 0 ? "!" : "");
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
        open(false);
      }
    } else if (pick < 67 || (pick < 74 && isOpen())) {  // Restart this role, over slots it can read
      const std::string l = newLabel('r');
      // Every confirmed restart: the player agreed to lose whatever the
      // slots hold (round 5); if it isn't done, any of it may come back.
      for (int slot = 0; slot < 2; ++slot) {
        const std::string there = labelIn(cards_[inBay_], kIds[id_], slot);
        if (!there.empty()) {
          consented_.insert(there);
          dead_.erase(there);
        }
      }
      trace_ += " reset:" + l;
      const bool done = slots_->restart(stateOf(l)).done;
      trace_ += done ? "+" : "-";
      if (done) {
        verified_.insert(l);
        movedPast(l);
      }
    } else if (pick < 74) {  // Restart this role, from the unreadable-saves error
      const std::string l = newLabel('o');
      // The player agreed to lose whatever the slots hold; if the restart
      // isn't done, any of it may come back, as the error says.
      for (int slot = 0; slot < 2; ++slot) {
        const std::string there = labelIn(cards_[inBay_], kIds[id_], slot);
        if (!there.empty()) {
          consented_.insert(there);
          dead_.erase(there);
        }
      }
      trace_ += " override:" + l;
      const bool done = slots_->restart(stateOf(l)).done;
      trace_ += done ? "+" : "-";
      if (done) {
        verified_.insert(l);
        movedPast(l);
        known_ = {l};
      }
    } else if (pick < 80) {  // Play from the last readable save
      if (!isOpen() && slots_->hasReadableRecord()) {
        trace_ += " play-readable";
        open(true);
      }
    } else if (pick < 84) {  // another card goes in
      inBay_ = 1 - inBay_;
      trace_ += " swap";
    } else if (pick < 91) {  // another copy of the game saves, on either card
      external(static_cast<int>(rng_() % 2), static_cast<int>(rng_() % 2));
    } else if (pick < 95) {  // the other adventure
      id_ = 1 - id_;
      trace_ += " identity:" + std::string(1, kIds[id_].tag);
      open(false);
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
    if (rng_() % 8 == 0) {
      record = record.substr(0, rng_() % record.size());
    }
    cards_[card].files[slotPath(who.adventure, who.role, target)] = record;
    writtenOn_[card][id].insert(l);
    trace_ += " external:" + std::string(1, "AB"[card]) + l;
  }

  bool isOpen() const { return slots_->isFor(kIds[id_].adventure, kIds[id_].role); }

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
  std::set<std::string> failNextRead_;
  std::map<std::string, bool> lastReadFailed_;  // by path, in the bay
  Bay bay_{*this};
  std::unique_ptr<SaveSlots> slots_;
  int id_ = 0;

  std::set<std::string> own_;        // written by this game, verified or not
  std::set<std::string> verified_;   // ...and reported saved
  std::set<std::string> known_;      // seen by the open slots, or written by them
  std::set<std::string> dead_;       // moved past: must never load again
  std::set<std::string> consented_;  // the player agreed to lose
  std::set<std::string> replaceable_;  // slots the player agreed to replace unread
  std::set<std::string> writtenOn_[2][2];  // every label written, per card and identity
};

}  // namespace

TEST_CASE("save slots against a model: random faults, cards and restarts never break the invariants") {
  // 250 seeded runs of 60 steps: about 0.2 s in a plain build, under a
  // second with ASan and UBSan. A deeper search, by hand:
  //   TANDEM_MODEL_RUNS=30000 TANDEM_MODEL_STEPS=150 \
  //     build/engine/tandem_engine_tests -tc='save slots against a model*'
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

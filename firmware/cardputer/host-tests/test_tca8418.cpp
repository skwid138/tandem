#include <doctest.h>

#include <deque>
#include <map>
#include <string>
#include <vector>

#include "keyboard.hpp"
#include "tca8418.hpp"

using namespace tandem::cardputer;
namespace reg = tandem::cardputer::tca8418;

namespace {

// The raw event byte for a key at printed grid position (x, y), as the chip
// numbers it: M5Cardputer 1.2.0 maps chip (row, col) to x = 2*row + (col > 3),
// y = col % 4, and the chip numbers keys row*10 + col + 1 (bit 7: pressed).
std::uint8_t rawFor(int x, int y, bool pressed) {
  const int row = x / 2;
  const int col = y + 4 * (x % 2);
  return static_cast<std::uint8_t>((pressed ? 0x80 : 0) | (row * 10 + col + 1));
}

// The codes of the few keys the batch tests press, as M5Cardputer's table
// gives them; (x, y) is (column, row) on the printed grid.
tandem::cardputer::KeyCodes codesOnGrid(int x, int y) {
  namespace m5key = tandem::cardputer::m5key;
  if (x == 1 && y == 2) return {m5key::kShift, m5key::kShift, 0};
  if (x == 0 && y == 3) return {m5key::kCtrl, m5key::kCtrl, 0};
  if (x == 1 && y == 1) return {'q', 'Q', 0};
  if (x == 2 && y == 1) return {'w', 'W', 0};
  return {'a', 'A', 0};  // (2, 2)
}

// A TCA8418 with a key-event FIFO, an interrupt status register and the
// event counter, enough for the drain logic. Two assumptions the chip may not
// share: a push always sets K_INT (whether the chip sets it with KE_IEN = 0 is
// not known), and a failed read pops nothing (on the bus, a read can fail
// after the chip has popped its event).
class FakeChip : public Tca8418Bus {
 public:
  std::deque<std::uint8_t> fifo;
  std::uint8_t intStat = 0;
  bool failReads = false;
  // True: a lost event raises OVR_FLOW_INT, and the newest event is the one
  // lost, as the datasheet's main text describes for OVR_FLOW_M = 0
  // (SCPS215G section 8.3.1.4). False: a lost event raises no flag, one
  // reading of the overflow erratum (section 8.6.4.1) for CFG = 0, which this
  // firmware never changes. Which reading the chip follows is not known.
  bool flagsOverflow = true;
  std::map<std::uint8_t, std::vector<std::uint8_t>> writes;
  int reads = 0;

  void push(std::uint8_t raw) {
    if (fifo.size() >= 10) {
      if (flagsOverflow) intStat |= reg::kIntOverflow;  // overflow: the event is lost
    } else {
      fifo.push_back(raw);
    }
    intStat |= reg::kIntKey;
  }

  bool read(std::uint8_t r, std::uint8_t& value) override {
    ++reads;
    if (failReads) return false;
    switch (r) {
      case reg::kKeyLockEventCount: value = static_cast<std::uint8_t>(fifo.size()); return true;
      case reg::kIntStat: value = intStat; return true;
      case reg::kKeyEventA:
        if (fifo.empty()) {
          value = 0;
        } else {
          value = fifo.front();
          fifo.pop_front();
        }
        return true;
      default: value = 0; return true;
    }
  }
  bool write(std::uint8_t r, std::uint8_t value) override {
    writes[r].push_back(value);
    if (r == reg::kIntStat) intStat &= static_cast<std::uint8_t>(~value);  // write 1 to clear
    return true;
  }
};

}  // namespace

TEST_CASE("decoding matches the library's grid for every key") {
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 14; ++x) {
      for (bool pressed : {true, false}) {
        const auto t = decodeKeyEvent(rawFor(x, y, pressed));
        REQUIRE(t);
        CHECK(t->x == x);
        CHECK(t->y == y);
        CHECK(t->pressed == pressed);
      }
    }
  }
}

TEST_CASE("no event, GPIO events and keys outside the 7 x 8 matrix decode to nothing") {
  CHECK_FALSE(decodeKeyEvent(0x00));
  CHECK_FALSE(decodeKeyEvent(0x80));
  CHECK_FALSE(decodeKeyEvent(0x5B));  // GPIO event range 0x5B..0x72
  CHECK_FALSE(decodeKeyEvent(0xDB));
  CHECK_FALSE(decodeKeyEvent(0x80 | 9));   // row 0, column 8: not wired
  CHECK_FALSE(decodeKeyEvent(0x80 | 71));  // row 7: not wired
}

TEST_CASE("one poll drains the whole FIFO in order and clears the interrupt") {
  FakeChip chip;
  chip.push(rawFor(2, 2, true));   // a down
  chip.push(rawFor(2, 1, true));   // Shift down
  chip.push(rawFor(2, 2, false));  // a up
  const Drained d = drainKeyEvents(chip);
  REQUIRE(d.ok);
  CHECK_FALSE(d.overflow);
  REQUIRE(d.count == 3);
  CHECK((d.events[0].x == 2 && d.events[0].y == 2 && d.events[0].pressed));
  CHECK((d.events[1].x == 2 && d.events[1].y == 1 && d.events[1].pressed));
  CHECK((d.events[2].x == 2 && d.events[2].y == 2 && !d.events[2].pressed));
  CHECK(chip.fifo.empty());
  CHECK(chip.intStat == 0);
}

TEST_CASE("a full FIFO of ten events is drained in one poll") {
  FakeChip chip;
  for (int i = 0; i < 10; ++i) chip.push(rawFor(i, 0, i % 2 == 0));
  const Drained d = drainKeyEvents(chip);
  CHECK(d.count == 10);
  CHECK(chip.fifo.empty());
  // A full FIFO can't be told apart from one that lost an eleventh event
  // without the flag, so it counts as an overflow.
  CHECK(d.overflow);
}

TEST_CASE("an overflow is reported so the caller can release every key") {
  FakeChip chip;
  for (int i = 0; i < 12; ++i) chip.push(rawFor(i % 14, 1, true));
  const Drained d = drainKeyEvents(chip);
  CHECK(d.overflow);
  CHECK(d.count == 10);
  CHECK(chip.intStat == 0);  // cleared, so the next overflow is seen too
}

TEST_CASE("a FIFO that filled up counts as an overflow even if the chip raises no flag") {
  FakeChip chip;
  chip.flagsOverflow = false;
  for (int i = 0; i < 12; ++i) chip.push(rawFor(i % 14, 1, true));
  REQUIRE((chip.intStat & reg::kIntOverflow) == 0);
  const Drained d = drainKeyEvents(chip);
  CHECK(d.overflow);
  CHECK(d.count == 10);
}

TEST_CASE("a key pressed in the batch that overflowed is not left held") {
  // Shift goes down, nine more events fill the FIFO, and the releases of
  // 'w' and Shift are lost. Forgetting held keys before applying the batch
  // would leave Shift held, and every later letter would come out capital.
  FakeChip chip;
  chip.push(rawFor(1, 2, true));  // Shift down
  for (int i = 0; i < 4; ++i) {
    chip.push(rawFor(1, 1, true));  // q
    chip.push(rawFor(1, 1, false));
  }
  chip.push(rawFor(2, 1, true));   // w down: the tenth event
  chip.push(rawFor(2, 1, false));  // lost
  chip.push(rawFor(1, 2, false));  // Shift up: lost
  KeyTranslator keys;
  std::string typed;
  const auto type = [&typed](const tandem::KeyEvent& e) { typed += e.ch; };
  CHECK(applyKeyBatch(keys, drainKeyEvents(chip), 0, codesOnGrid, type));
  CHECK(typed == "QQQQW");  // the batch itself still counts Shift
  const auto a = keys.press(static_cast<std::uint8_t>(2 * kKeyColumns + 2), codesOnGrid(2, 2), 100);
  REQUIRE(a);
  CHECK(a->ch == 'a');
}

TEST_CASE("a key held before the batch that overflowed is forgotten too") {
  // Ctrl held from an earlier poll; its release is among the lost events.
  // Kept, it would make every later key do nothing.
  KeyTranslator keys;
  CHECK_FALSE(keys.press(static_cast<std::uint8_t>(3 * kKeyColumns + 0), codesOnGrid(0, 3), 0));
  FakeChip chip;
  for (int i = 0; i < 5; ++i) {
    chip.push(rawFor(1, 1, true));  // q, which Ctrl swallows
    chip.push(rawFor(1, 1, false));
  }
  chip.push(rawFor(0, 3, false));  // Ctrl up: lost
  std::string typed;
  const auto type = [&typed](const tandem::KeyEvent& e) { typed += e.ch; };
  CHECK(applyKeyBatch(keys, drainKeyEvents(chip), 10, codesOnGrid, type));
  CHECK(typed.empty());  // Ctrl was still held while q was pressed
  const auto a = keys.press(static_cast<std::uint8_t>(2 * kKeyColumns + 2), codesOnGrid(2, 2), 100);
  REQUIRE(a);
  CHECK(a->ch == 'a');
}

TEST_CASE("a stuck interrupt with an empty FIFO is cleared") {
  // The library's reader cleared its flag only on an edge, so an event that
  // arrived in between left INT low for good (review 2, C2). Polling the
  // count and clearing whatever status is set cannot get stuck.
  FakeChip chip;
  chip.intStat = reg::kIntKey;
  const Drained d = drainKeyEvents(chip);
  CHECK(d.ok);
  CHECK(d.count == 0);
  CHECK(chip.intStat == 0);
}

TEST_CASE("an event that arrives between polls is picked up by the next poll") {
  FakeChip chip;
  chip.push(rawFor(0, 0, true));
  CHECK(drainKeyEvents(chip).count == 1);
  chip.push(rawFor(0, 0, false));
  const Drained d = drainKeyEvents(chip);
  REQUIRE(d.count == 1);
  CHECK_FALSE(d.events[0].pressed);
}

TEST_CASE("undecodable bytes in the FIFO are skipped, not counted") {
  FakeChip chip;
  chip.push(0x5B);  // a GPIO event
  chip.push(rawFor(3, 3, true));
  const Drained d = drainKeyEvents(chip);
  REQUIRE(d.count == 1);
  CHECK(d.events[0].x == 3);
}

TEST_CASE("an I2C failure is reported and nothing is invented") {
  FakeChip chip;
  chip.push(rawFor(1, 1, true));
  chip.failReads = true;
  const Drained d = drainKeyEvents(chip);
  CHECK_FALSE(d.ok);
  CHECK(d.count == 0);
}

TEST_CASE("configure sets up the 7 x 8 matrix and empties the FIFO") {
  FakeChip chip;
  chip.push(rawFor(5, 2, true));
  chip.intStat |= reg::kIntOverflow;
  REQUIRE(configureKeypad(chip));
  CHECK(chip.writes[reg::kKeypadGpio1].back() == 0x7F);  // rows 0-6
  CHECK(chip.writes[reg::kKeypadGpio2].back() == 0xFF);  // columns 0-7
  CHECK(chip.writes[reg::kKeypadGpio3].back() == 0x00);  // columns 8-9 unused
  CHECK(chip.fifo.empty());
  CHECK(chip.intStat == 0);
  CHECK(chip.writes.count(reg::kConfig) == 0);  // CFG is never written (docs/keyboard.md, Overflow)
}

TEST_CASE("a stuck interrupt line triggers a reconfiguration once, after the delay") {
  StuckInterruptWatch w;
  CHECK_FALSE(w.update(true, false, 1000));                         // starts watching
  CHECK_FALSE(w.update(true, false, 1000 + kStuckInterruptMs - 1));
  CHECK(w.update(true, false, 1000 + kStuckInterruptMs));           // stuck: reconfigure
  CHECK_FALSE(w.update(true, false, 1000 + kStuckInterruptMs + 1)); // starts over
}

TEST_CASE("activity or a released line resets the stuck-interrupt watch") {
  StuckInterruptWatch w;
  w.update(true, false, 0);
  CHECK_FALSE(w.update(true, true, kStuckInterruptMs));   // events arrived: fine
  CHECK_FALSE(w.update(true, false, kStuckInterruptMs + 1));
  CHECK_FALSE(w.update(false, false, 2 * kStuckInterruptMs + 2));  // line high: fine
  CHECK_FALSE(w.update(true, false, 3 * kStuckInterruptMs));
  CHECK_FALSE(w.update(true, false, 4 * kStuckInterruptMs - 1));
}

// Normal batches through applyKeyBatch, and the edges of the full-FIFO rule
// (independent review of the fix, 2026-12-20).
namespace {
std::uint8_t idOf(int x, int y) { return static_cast<std::uint8_t>(y * kKeyColumns + x); }
tandem::cardputer::KeyCodes codesX(int x, int y) {
  namespace m5key = tandem::cardputer::m5key;
  if (x == 13 && y == 0) return {m5key::kBackspace, m5key::kBackspace, m5key::kDelete};
  return codesOnGrid(x, y);
}
}  // namespace

TEST_CASE("a normal batch keeps held keys across polls and reports no overflow") {
  FakeChip chip;
  KeyTranslator keys;
  std::string typed;
  const auto type = [&typed](const tandem::KeyEvent& e) { typed += e.ch; };
  chip.push(rawFor(1, 2, true));  // Shift down, poll 1
  CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 0, codesOnGrid, type));
  chip.push(rawFor(2, 2, true));  // a, poll 2
  chip.push(rawFor(2, 2, false));
  CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 5, codesOnGrid, type));
  CHECK(typed == "A");
}

TEST_CASE("nine events are not an overflow") {
  FakeChip chip;
  for (int i = 0; i < 9; ++i) chip.push(rawFor(1, 1, i % 2 == 0));
  CHECK_FALSE(drainKeyEvents(chip).overflow);
}

TEST_CASE("a release in the next batch for a forgotten key does nothing") {
  FakeChip chip;
  chip.flagsOverflow = false;
  KeyTranslator keys(RepeatTiming{400, 50});
  int events = 0;
  const auto count = [&events](const tandem::KeyEvent&) { ++events; };
  chip.push(rawFor(1, 2, true));    // Shift down
  chip.push(rawFor(13, 0, true));   // Backspace down
  for (int i = 0; i < 8; ++i) chip.push(rawFor(1, 1, false));  // q releases of an unheld key: no-ops
  chip.push(rawFor(1, 1, true));    // lost
  CHECK(applyKeyBatch(keys, drainKeyEvents(chip), 0, codesX, count));
  CHECK(events == 1);  // Backspace once
  CHECK_FALSE(keys.repeat(10000));
  chip.push(rawFor(13, 0, false));  // Backspace up, untracked now
  chip.push(rawFor(1, 2, false));   // Shift up, untracked now
  CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 20000, codesX, count));
  CHECK(events == 1);
  CHECK_FALSE(keys.repeat(30000));
  const auto a = keys.press(idOf(2, 2), codesOnGrid(2, 2), 30000);
  REQUIRE(a);
  CHECK(a->ch == 'a');
}

TEST_CASE("a partial read after an I2C failure still resets on a full FIFO") {
  struct Failing : FakeChip {
    int okPops = 3;
    bool read(std::uint8_t r, std::uint8_t& v) override {
      if (r == reg::kKeyEventA && okPops-- <= 0) return false;
      return FakeChip::read(r, v);
    }
  } chip;
  chip.flagsOverflow = false;
  chip.push(rawFor(1, 2, true));  // Shift down
  for (int i = 0; i < 10; ++i) chip.push(rawFor(1, 1, i % 2 == 0));
  KeyTranslator keys;
  std::string typed;
  const auto type = [&typed](const tandem::KeyEvent& e) { typed += e.ch; };
  const Drained d = drainKeyEvents(chip);
  CHECK_FALSE(d.ok);
  CHECK(d.overflow);
  CHECK(d.count == 3);
  CHECK(applyKeyBatch(keys, d, 0, codesOnGrid, type));
  CHECK(typed == "Q");
  const auto a = keys.press(idOf(2, 2), codesOnGrid(2, 2), 10);
  REQUIRE(a);
  CHECK(a->ch == 'a');
}

TEST_CASE("a count register above 10 reads at most 10 and counts as overflow") {
  struct Over : FakeChip {
    bool read(std::uint8_t r, std::uint8_t& v) override {
      if (r == reg::kKeyLockEventCount) { v = 0x7F; ++reads; return true; }  // KLEC=15, lock bits set
      return FakeChip::read(r, v);
    }
  } chip;
  for (int i = 0; i < 10; ++i) chip.push(rawFor(1, 1, true));
  const Drained d = drainKeyEvents(chip);
  CHECK(d.overflow);
  CHECK(d.count == 10);
  CHECK(chip.reads == 2 + 10);  // the status, the count and ten pops, no more
}

TEST_CASE("the cost of the full-FIFO rule: ten events with none lost forget a Shift still held") {
  FakeChip chip;
  KeyTranslator keys;
  std::string typed;
  const auto type = [&typed](const tandem::KeyEvent& e) { typed += e.ch; };
  chip.push(rawFor(1, 2, true));  // Shift down and kept held
  for (int i = 0; i < 9; ++i) chip.push(rawFor(1, 1, i % 2 == 0));
  REQUIRE(chip.intStat == reg::kIntKey);  // nothing lost
  CHECK(applyKeyBatch(keys, drainKeyEvents(chip), 0, codesOnGrid, type));
  chip.push(rawFor(2, 2, true));  // a, Shift still physically held
  CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 5, codesOnGrid, type));
  CHECK(typed == "QQQQQa");  // documented cost: lower case
}

TEST_CASE("releases in normal batches release modifiers and stop the repeat") {
  FakeChip chip;
  KeyTranslator keys(RepeatTiming{400, 50});
  std::string typed;
  const auto type = [&typed](const tandem::KeyEvent& e) { typed += e.key == tandem::Key::Backspace ? '<' : e.ch; };
  chip.push(rawFor(1, 2, true));    // Shift down
  chip.push(rawFor(2, 2, true));    // a
  chip.push(rawFor(1, 2, false));   // Shift up
  chip.push(rawFor(13, 0, true));   // Backspace down
  CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 0, codesX, type));
  chip.push(rawFor(13, 0, false));  // Backspace up, next poll
  CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 5, codesX, type));
  CHECK_FALSE(keys.repeat(10000));
  chip.push(rawFor(2, 2, true));
  CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 10000, codesX, type));
  CHECK(typed == "A<a");
}

// Cases from the independent reviews of the overflow fix (2026-12-20).
namespace {
const auto noop = [](const tandem::KeyEvent&) {};
}  // namespace

TEST_CASE("an overflow flag with fewer than ten events queued still counts") {
  // The flag alone must count: a loss after one poll read the status leaves
  // the flag for the next poll, with a short FIFO (the next case).
  FakeChip chip;
  chip.push(rawFor(1, 2, true));  // Shift down; its release was the lost event
  chip.intStat |= reg::kIntOverflow;
  KeyTranslator keys;
  std::string typed;
  const auto type = [&typed](const tandem::KeyEvent& e) { typed += e.ch; };
  CHECK(applyKeyBatch(keys, drainKeyEvents(chip), 0, codesOnGrid, type));
  const auto a = keys.press(idOf(2, 2), codesOnGrid(2, 2), 10);
  REQUIRE(a);
  CHECK(a->ch == 'a');
}

TEST_CASE("a loss right after a poll reads the count is caught by the next poll") {
  // Nine events queued. Between the count read and the first pop, Shift goes
  // down (the tenth event) and up (lost, OVR_FLOW_INT raised). This poll
  // can't see the loss; the next one must, so this one must not clear the
  // late flag, and must read the status before the count.
  struct Late : FakeChip {
    bool injected = false;
    bool read(std::uint8_t r, std::uint8_t& v) override {
      const bool ok = FakeChip::read(r, v);
      if (r == reg::kKeyLockEventCount && !injected) {
        injected = true;
        push(rawFor(1, 2, true));
        push(rawFor(1, 2, false));
      }
      return ok;
    }
  } chip;
  for (int i = 0; i < 9; ++i) chip.push(rawFor(1, 1, i % 2 == 0));
  KeyTranslator keys;
  CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 0, codesOnGrid, noop));
  CHECK(applyKeyBatch(keys, drainKeyEvents(chip), 5, codesOnGrid, noop));
  const auto a = keys.press(idOf(2, 2), codesOnGrid(2, 2), 10);
  REQUIRE(a);
  CHECK(a->ch == 'a');
}

TEST_CASE("releasing any other key doesn't stop a repeat") {
  // The key id must tell every key apart: with two keys sharing an id,
  // releasing one would stop the other's repeat.
  const auto codes = [](int x, int y) -> KeyCodes {
    namespace m5key = tandem::cardputer::m5key;
    if (x == 13 && y == 0) return {m5key::kBackspace, m5key::kBackspace, m5key::kDelete};
    return {'a', 'A', 0};
  };
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 14; ++x) {
      if (x == 13 && y == 0) continue;
      CAPTURE(x);
      CAPTURE(y);
      FakeChip chip;
      KeyTranslator keys(RepeatTiming{400, 50});
      chip.push(rawFor(x, y, true));
      chip.push(rawFor(13, 0, true));  // Backspace down and held
      chip.push(rawFor(x, y, false));
      CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 0, codes, noop));
      CHECK(keys.repeat(400));
    }
  }
}

TEST_CASE("a press in a batch starts its repeat delay at the poll's time") {
  FakeChip chip;
  KeyTranslator keys(RepeatTiming{400, 50});
  chip.push(rawFor(13, 0, true));  // Backspace
  CHECK_FALSE(applyKeyBatch(keys, drainKeyEvents(chip), 1000, codesX, noop));
  CHECK_FALSE(keys.repeat(1399));
  CHECK(keys.repeat(1400));
}

TEST_CASE("lock bits in the count register are neither events nor an overflow") {
  // Bits 4-6 of KEY_LCK_EC are lock state, which another app may have set.
  // Unmasked, they would make every poll an overflow.
  struct Locked : FakeChip {
    bool read(std::uint8_t r, std::uint8_t& v) override {
      if (r == reg::kKeyLockEventCount) {
        v = static_cast<std::uint8_t>(0x70 | fifo.size());
        ++reads;
        return true;
      }
      return FakeChip::read(r, v);
    }
  } chip;
  for (int i = 0; i < 3; ++i) chip.push(rawFor(1, 1, true));
  const Drained d = drainKeyEvents(chip);
  CHECK_FALSE(d.overflow);
  CHECK(d.count == 3);
}

TEST_CASE("events are drained even if INT_STAT reads 0") {
  // Whether the chip sets K_INT with KE_IEN = 0 (CFG = 0) is not known: the
  // count, not the status, decides what to pop.
  FakeChip chip;
  chip.push(rawFor(2, 2, true));
  chip.push(rawFor(2, 2, false));
  chip.intStat = 0;
  const Drained d = drainKeyEvents(chip);
  CHECK(d.count == 2);
  CHECK(chip.fifo.empty());
}

TEST_CASE("an empty poll costs two reads and no write") {
  FakeChip chip;
  const Drained d = drainKeyEvents(chip);
  CHECK(d.ok);
  CHECK(d.count == 0);
  CHECK(chip.reads == 2);
  CHECK(chip.writes.empty());
}

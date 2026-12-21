#pragma once

// The Cardputer ADV keyboard: the TCA8418 polled on every loop pass
// (tca8418.hpp), its events translated to tandem::KeyEvents
// (key_translator.hpp). Replaces M5Cardputer's reader, which could lock up
// and lose releases (docs/keyboard.md, "Our own reader").

#include <cstdint>

#include "key_translator.hpp"
#include "tca8418.hpp"
#include "tandem/input.hpp"

namespace tandem::cardputer {

// Columns of the printed grid: a key's id for the translator is
// row * kKeyColumns + column.
inline constexpr int kKeyColumns = 14;

// Applies one drained batch to `keys` and passes every resulting event to
// `deliver`; `codesAt(x, y)` gives a key's codes. After an overflow, events
// were lost, maybe releases: every held key and modifier is forgotten rather
// than kept "down" forever, and keys still held count again from their next
// press. Returns whether the batch overflowed. Header-only so the host tests
// run it without M5Cardputer.
template <typename CodesAt, typename Deliver>
bool applyKeyBatch(KeyTranslator& keys, const Drained& d, std::uint32_t nowMs, CodesAt codesAt,
                   Deliver deliver) {
  for (int i = 0; i < d.count; ++i) {
    const KeyTransition& t = d.events[i];
    const auto id = static_cast<std::uint8_t>(t.y * kKeyColumns + t.x);
    const KeyCodes codes = codesAt(t.x, t.y);
    if (t.pressed) {
      if (const auto event = keys.press(id, codes, nowMs)) deliver(*event);
    } else {
      keys.release(id, codes);
    }
  }
  // After the batch, not before: with OVR_FLOW_M = 0 the chip keeps the
  // oldest events and loses the newest, so a press in this batch may have
  // lost its release. The firmware never writes CFG, so OVR_FLOW_M is 0 after
  // power-on but inherited from the app before a software reset. With it set,
  // the chip loses the oldest events instead and this order still leaves
  // nothing latched (docs/keyboard.md, Overflow). Firmware that sets it, for
  // example to enable the overflow interrupt (the erratum, SCPS215G section
  // 8.6.4.1, needs both bits), must move the reset before the batch.
  if (d.overflow) {
    keys.reset();
  }
  return d.overflow;
}

class Keyboard {
 public:
  using Handler = void (*)(const KeyEvent&);

  // Sets the controller up. False if it didn't answer; poll() keeps trying.
  bool begin();

  // Drains the controller's FIFO, delivers every resulting KeyEvent and a
  // due repeat to `handler`, and recovers from a FIFO overflow (all keys
  // count as released) or a stuck INT line (the chip is set up again).
  void poll(std::uint32_t nowMs, Handler handler);

  // Diagnostics: overflows and reconfigurations since boot.
  std::uint32_t overflows() const { return overflows_; }
  std::uint32_t recoveries() const { return recoveries_; }

 private:
  KeyTranslator keys_;
  StuckInterruptWatch watch_;
  std::uint32_t overflows_ = 0;
  std::uint32_t recoveries_ = 0;
};

}  // namespace tandem::cardputer

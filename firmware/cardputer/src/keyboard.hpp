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

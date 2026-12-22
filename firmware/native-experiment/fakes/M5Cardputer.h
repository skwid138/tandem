#pragma once

// Native experiment: a thin stand-in for M5Cardputer 1.2.0 (commit 2d4fa66).
// The key table is the library's own (utility/Keyboard/Keyboard.h, whose
// getKeyValue() is inline); its keyboard readers are not compiled, because the
// firmware never starts them (M5Cardputer.begin(cfg, false)).

#include <M5Unified.h>

#include "utility/Keyboard/Keyboard.h"

namespace m5 {

class M5_CARDPUTER {
 public:
  void begin(M5Unified::config_t cfg, bool enableKeyboard = true);

  Keyboard_Class Keyboard = Keyboard_Class();
};

}  // namespace m5

extern m5::M5_CARDPUTER M5Cardputer;

#pragma once

// Hardware-validation aids, only in env:cardputer-diag (TANDEM_DIAG): an SD
// write/read-back self-test and a key-event display, so the keyboard mapping
// and SD storage can be checked on the device apart from the game.

#include <string>

#include "tandem/input.hpp"
#include "tandem/storage.hpp"

namespace tandem::cardputer {

// Writes, reads back and compares two alternating files (slot0/ and slot1/,
// like the engine's save slots) through `saves`, which the caller roots in a
// directory of its own. Returns a short multi-line report.
std::string runSdSelfTest(Storage& saves);

// "Character 'a' (0x61)", "Up", ... for the key-test screen and the log.
std::string describeKey(const KeyEvent& event);

}  // namespace tandem::cardputer

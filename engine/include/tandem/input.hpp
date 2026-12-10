#pragma once

#include <cstdint>

namespace tandem {

// Semantic keys. A platform backend maps its physical keys to these, so the
// engine never sees scan codes or keyboard matrices. The Cardputer mapping is
// documented in docs/keyboard.md once verified against the hardware library.
enum class Key : std::uint8_t {
  Character,  // a printable ASCII character, in KeyEvent::ch
  Enter,
  Backspace,
  Escape,
  Tab,
  Up,
  Down,
  Left,
  Right,
};

struct KeyEvent {
  Key key = Key::Character;
  // Set only when key == Key::Character: printable ASCII, 0x20..0x7E.
  // Shift is already applied ('a' vs 'A').
  char ch = 0;
};

inline KeyEvent characterKey(char c) { return KeyEvent{Key::Character, c}; }
inline KeyEvent namedKey(Key k) { return KeyEvent{k, 0}; }

}  // namespace tandem

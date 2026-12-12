#pragma once

#include <optional>
#include <vector>

#include <SDL.h>

#include "tandem/input.hpp"

namespace tandem::desktop {

// Simulator controls. They use keys the game never sees (function keys and
// Ctrl+Q), so a player's input can't trigger them and they can't reach a game.
enum class SimCommand {
  None,
  SelectLeft,    // F1
  SelectRight,   // F2
  ReloadActive,  // F5
  ReloadBoth,    // Shift+F5
  ResetActive,   // F6
  ToggleSound,   // F10
  Screenshot,    // F12
  Quit,          // Ctrl+Q
};

// The simulator command for a key press, or None. Auto-repeat never repeats a
// command: holding F12 takes one screenshot, not dozens.
SimCommand simCommandFor(SDL_Keycode key, Uint16 mod, bool repeat);

// The game key for a non-printing key press: arrows, Enter (either one),
// Backspace, Escape, Tab. Printable characters come from SDL_TEXTINPUT
// instead (gameKeysForText), so Shift and the keyboard layout apply. Keys
// held with Ctrl, Alt or Cmd/Super are shortcuts, never game input.
std::optional<KeyEvent> gameKeyFor(SDL_Keycode key, Uint16 mod);

// The game keys for an SDL_TEXTINPUT event's UTF-8 text: one Character key per
// printable ASCII character. Anything else (accented letters, emoji) is
// dropped, because the engine accepts printable ASCII only.
std::vector<KeyEvent> gameKeysForText(const char* utf8);

}  // namespace tandem::desktop

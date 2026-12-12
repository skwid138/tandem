#include "key_mapping.hpp"

namespace tandem::desktop {

namespace {
constexpr Uint16 kShortcutModifiers = static_cast<Uint16>(KMOD_CTRL | KMOD_ALT | KMOD_GUI);
}

SimCommand simCommandFor(SDL_Keycode key, Uint16 mod, bool repeat) {
  if (repeat) {
    return SimCommand::None;
  }
  switch (key) {
    case SDLK_F1:
      return SimCommand::SelectLeft;
    case SDLK_F2:
      return SimCommand::SelectRight;
    case SDLK_F5:
      return (mod & KMOD_SHIFT) ? SimCommand::ReloadBoth : SimCommand::ReloadActive;
    case SDLK_F6:
      return SimCommand::ResetActive;
    case SDLK_F10:
      return SimCommand::ToggleSound;
    case SDLK_F12:
      return SimCommand::Screenshot;
    case SDLK_q:
      return (mod & KMOD_CTRL) ? SimCommand::Quit : SimCommand::None;
    default:
      return SimCommand::None;
  }
}

std::optional<KeyEvent> gameKeyFor(SDL_Keycode key, Uint16 mod) {
  if (mod & kShortcutModifiers) {
    return std::nullopt;
  }
  switch (key) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
      return namedKey(Key::Enter);
    case SDLK_BACKSPACE:
      return namedKey(Key::Backspace);
    case SDLK_ESCAPE:
      return namedKey(Key::Escape);
    case SDLK_TAB:
      return namedKey(Key::Tab);
    case SDLK_UP:
      return namedKey(Key::Up);
    case SDLK_DOWN:
      return namedKey(Key::Down);
    case SDLK_LEFT:
      return namedKey(Key::Left);
    case SDLK_RIGHT:
      return namedKey(Key::Right);
    default:
      return std::nullopt;
  }
}

std::vector<KeyEvent> gameKeysForText(const char* utf8) {
  std::vector<KeyEvent> keys;
  if (utf8 == nullptr) {
    return keys;
  }
  for (const char* p = utf8; *p != '\0'; ++p) {
    // Bytes of a multi-byte UTF-8 sequence are all >= 0x80, so this drops
    // non-ASCII characters whole.
    if (*p >= 0x20 && *p <= 0x7E) {
      keys.push_back(characterKey(*p));
    }
  }
  return keys;
}

}  // namespace tandem::desktop

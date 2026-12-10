#include <doctest.h>

#include <string>

#include "key_mapping.hpp"

using tandem::Key;
using tandem::desktop::gameKeyFor;
using tandem::desktop::gameKeysForText;
using tandem::desktop::SimCommand;
using tandem::desktop::simCommandFor;

TEST_CASE("non-printing keys map to game keys") {
  const std::pair<SDL_Keycode, Key> cases[] = {
      {SDLK_RETURN, Key::Enter}, {SDLK_KP_ENTER, Key::Enter}, {SDLK_BACKSPACE, Key::Backspace},
      {SDLK_ESCAPE, Key::Escape}, {SDLK_TAB, Key::Tab},        {SDLK_UP, Key::Up},
      {SDLK_DOWN, Key::Down},     {SDLK_LEFT, Key::Left},      {SDLK_RIGHT, Key::Right},
  };
  for (const auto& c : cases) {
    const auto mapped = gameKeyFor(c.first, KMOD_NONE);
    REQUIRE(mapped.has_value());
    CHECK(mapped->key == c.second);
    CHECK(mapped->ch == 0);
  }
  // Shift doesn't stop a named key (Shift+Tab is still Tab to the game).
  CHECK(gameKeyFor(SDLK_TAB, KMOD_LSHIFT).has_value());
}

TEST_CASE("printable keys come only from text input, never from key presses") {
  CHECK_FALSE(gameKeyFor(SDLK_a, KMOD_NONE).has_value());
  CHECK_FALSE(gameKeyFor(SDLK_1, KMOD_NONE).has_value());
  CHECK_FALSE(gameKeyFor(SDLK_SPACE, KMOD_NONE).has_value());
}

TEST_CASE("shortcut modifiers keep keys away from the game") {
  for (const Uint16 mod : {Uint16{KMOD_LCTRL}, Uint16{KMOD_RCTRL}, Uint16{KMOD_LALT}, Uint16{KMOD_LGUI}}) {
    CHECK_FALSE(gameKeyFor(SDLK_RETURN, mod).has_value());
    CHECK_FALSE(gameKeyFor(SDLK_LEFT, mod).has_value());
  }
}

TEST_CASE("simulator controls never collide with game keys") {
  CHECK(simCommandFor(SDLK_F1, KMOD_NONE, false) == SimCommand::SelectLeft);
  CHECK(simCommandFor(SDLK_F2, KMOD_NONE, false) == SimCommand::SelectRight);
  CHECK(simCommandFor(SDLK_F5, KMOD_NONE, false) == SimCommand::ReloadActive);
  CHECK(simCommandFor(SDLK_F5, KMOD_LSHIFT, false) == SimCommand::ReloadBoth);
  CHECK(simCommandFor(SDLK_F5, KMOD_RSHIFT, false) == SimCommand::ReloadBoth);
  CHECK(simCommandFor(SDLK_F6, KMOD_NONE, false) == SimCommand::ResetActive);
  CHECK(simCommandFor(SDLK_F12, KMOD_NONE, false) == SimCommand::Screenshot);
  CHECK(simCommandFor(SDLK_q, KMOD_LCTRL, false) == SimCommand::Quit);
  CHECK(simCommandFor(SDLK_q, KMOD_RCTRL, false) == SimCommand::Quit);

  // Plain q is the player's typing; the game keys are not commands.
  CHECK(simCommandFor(SDLK_q, KMOD_NONE, false) == SimCommand::None);
  CHECK(simCommandFor(SDLK_q, KMOD_LSHIFT, false) == SimCommand::None);
  for (const SDL_Keycode k : {SDLK_RETURN, SDLK_ESCAPE, SDLK_TAB, SDLK_BACKSPACE, SDLK_UP, SDLK_a, SDLK_1}) {
    CHECK(simCommandFor(k, KMOD_NONE, false) == SimCommand::None);
  }
  // And every simulator key is invisible to the game.
  for (const SDL_Keycode k : {SDLK_F1, SDLK_F2, SDLK_F5, SDLK_F6, SDLK_F12}) {
    CHECK_FALSE(gameKeyFor(k, KMOD_NONE).has_value());
  }
}

TEST_CASE("auto-repeat never repeats a simulator command") {
  CHECK(simCommandFor(SDLK_F12, KMOD_NONE, true) == SimCommand::None);
  CHECK(simCommandFor(SDLK_F6, KMOD_NONE, true) == SimCommand::None);
  CHECK(simCommandFor(SDLK_q, KMOD_LCTRL, true) == SimCommand::None);
}

TEST_CASE("text input becomes Character keys, printable ASCII only") {
  const auto keys = gameKeysForText("aB 1~\"");
  std::string typed;
  for (const auto& k : keys) {
    CHECK(k.key == Key::Character);
    typed += k.ch;
  }
  CHECK(typed == "aB 1~\"");

  // Accented letters and emoji are dropped whole, not as stray bytes.
  const auto mixed = gameKeysForText("caf\xC3\xA9!\xF0\x9F\x8C\xB1");
  typed.clear();
  for (const auto& k : mixed) {
    typed += k.ch;
  }
  CHECK(typed == "caf!");
  CHECK(gameKeysForText("\t\x7F").empty());
  CHECK(gameKeysForText("").empty());
  CHECK(gameKeysForText(nullptr).empty());
}

#include "keys.hpp"

namespace tandem::detail {

namespace {

struct Binding {
  InputMode mode;
  Key key;
  char ch;  // for Key::Character
  Command command;
  std::uint8_t number;  // for Command::Pick
};

// Every key binding: change a row here and its hint below.
//
// The Cardputer (M5Cardputer 1.2.0, docs/keyboard.md) has arrows and Escape
// only with Fn: Fn+; up, Fn+. down, Fn+, left, Fn+/ right, Fn+` Escape.
// Outside text entry the bare keys work too, so moving, paging and the menu
// need one key each. In text entry they type.
constexpr Binding kBindings[] = {
    {InputMode::Navigate, Key::Enter, 0, Command::Confirm, 0},
    {InputMode::Navigate, Key::Escape, 0, Command::Back, 0},
    {InputMode::Navigate, Key::Character, '`', Command::Back, 0},
    {InputMode::Navigate, Key::Backspace, 0, Command::Back, 0},
    {InputMode::Navigate, Key::Up, 0, Command::Up, 0},
    {InputMode::Navigate, Key::Down, 0, Command::Down, 0},
    {InputMode::Navigate, Key::Left, 0, Command::PageUp, 0},
    {InputMode::Navigate, Key::Right, 0, Command::PageDown, 0},
    {InputMode::Navigate, Key::Character, ';', Command::Up, 0},
    {InputMode::Navigate, Key::Character, '.', Command::Down, 0},
    {InputMode::Navigate, Key::Character, ',', Command::PageUp, 0},
    {InputMode::Navigate, Key::Character, '/', Command::PageDown, 0},
    {InputMode::Navigate, Key::Character, 'i', Command::Inventory, 0},
    {InputMode::Navigate, Key::Character, 'I', Command::Inventory, 0},
    {InputMode::Navigate, Key::Character, '1', Command::Pick, 1},
    {InputMode::Navigate, Key::Character, '2', Command::Pick, 2},
    {InputMode::Navigate, Key::Character, '3', Command::Pick, 3},
    {InputMode::Navigate, Key::Character, '4', Command::Pick, 4},
    {InputMode::Navigate, Key::Character, '5', Command::Pick, 5},
    {InputMode::Navigate, Key::Character, '6', Command::Pick, 6},
    {InputMode::Navigate, Key::Character, '7', Command::Pick, 7},
    {InputMode::Navigate, Key::Character, '8', Command::Pick, 8},
    {InputMode::Navigate, Key::Character, '9', Command::Pick, 9},
    // In text entry every other printable key types (Command::Type).
    {InputMode::TextEntry, Key::Enter, 0, Command::Confirm, 0},
    {InputMode::TextEntry, Key::Escape, 0, Command::Back, 0},
    {InputMode::TextEntry, Key::Backspace, 0, Command::Erase, 0},
    {InputMode::TextEntry, Key::Up, 0, Command::Up, 0},
    {InputMode::TextEntry, Key::Down, 0, Command::Down, 0},
    {InputMode::TextEntry, Key::Left, 0, Command::PageUp, 0},
    {InputMode::TextEntry, Key::Right, 0, Command::PageDown, 0},
};

}  // namespace

Command commandFor(InputMode mode, const KeyEvent& event, std::uint8_t& number) {
  number = 0;
  for (const Binding& b : kBindings) {
    if (b.mode == mode && b.key == event.key && (b.key != Key::Character || b.ch == event.ch)) {
      number = b.number;
      return b.command;
    }
  }
  if (mode == InputMode::TextEntry && event.key == Key::Character && event.ch >= 0x20 && event.ch <= 0x7E) {
    return Command::Type;
  }
  return Command::None;
}

namespace hints {
// "Esc" is Escape (Fn+` on the Cardputer) or the bare ` key, except at a
// prompt, where the bare ` types and an empty Enter goes back instead
// (Game's goesBack). ";/." are the keys printed with the
// up and down arrows.
const char* const kLibrary = "1-9 or ;/. and Enter: choose";
const char* const kTitle = "1-9 or ;/. and Enter: choose a role";
// In the library, Escape goes back to the list of adventures.
const char* const kTitleInLibrary = "1-9/Enter: choose a role  Esc: back";
const char* const kScene = "Enter: act  i: items  Esc: menu  ;/.";
const char* const kActions = "1-9/Enter: choose  Esc: back  i: items";
const char* const kPrompt = "Enter: try it  Empty Enter: back";
const char* const kMessage = "Any key: continue";
const char* const kInventory = "Esc: back  ;/.: scroll";
const char* const kEnding = "The end.  i: items  Esc: menu";
// Enter retries (Storage::refresh, then a reload); ;/. scroll a long error.
const char* const kError = "Fix it, then Enter: try again  ;/.";
// Saves that can't be read (the menu's Restart is the deliberate way out),
// or any error in the library (the menu leads to another adventure).
const char* const kErrorMenu = "Enter: try again  Esc: menu  ;/.";
const char* const kMenu = "1-9/Enter: choose  Esc: back";
const char* const kConfirm = "Enter: start over  Esc: keep playing";
// The confirmation in a menu opened from the error screen: nothing is being
// played there.
const char* const kConfirmFromError = "Enter: start over  Esc: back";
// Leaving a role whose latest progress couldn't be saved.
const char* const kConfirmLeave = "Enter: leave anyway  Esc: stay";
// Playing on from the save that can be read, replacing the one that can't.
const char* const kConfirmReadable = "Enter: use that save  Esc: back";
const char* const kRevealing = "Any key: show all";
const char* const kSaveFailed = "Saving failed! Progress may be lost.";
}  // namespace hints

}  // namespace tandem::detail

#pragma once

// Key bindings: the one place that says which key does what (architecture,
// "Screens"). Platforms only translate physical keys into KeyEvents.

#include <cstdint>

#include "tandem/input.hpp"

namespace tandem::detail {

enum class Command : std::uint8_t {
  None,
  Up,         // move the selection or scroll up
  Down,       // move the selection or scroll down
  PageUp,     // scroll up a screenful
  PageDown,   // scroll down a screenful
  Confirm,    // choose, open the actions, submit an answer
  Back,       // leave this screen
  Inventory,  // open or close the inventory
  Pick,       // choose entry `number` directly
  Erase,      // delete the last typed character
  Type,       // add the character to the answer
};

enum class InputMode : std::uint8_t {
  Navigate,   // every screen except text entry: letters may be shortcuts
  TextEntry,  // the prompt: every printable key types
};

// What `event` means in `mode`. Sets `number` (1..9) for Command::Pick.
Command commandFor(InputMode mode, const KeyEvent& event, std::uint8_t& number);

// Footer hints, kept beside the bindings so they change together. At most
// 39 characters each.
namespace hints {
extern const char* const kLibrary;
extern const char* const kTitle;
extern const char* const kTitleInLibrary;
extern const char* const kScene;
extern const char* const kActions;
extern const char* const kPrompt;
extern const char* const kMessage;
extern const char* const kInventory;
extern const char* const kEnding;
extern const char* const kError;
extern const char* const kErrorMenu;
extern const char* const kMenu;
extern const char* const kConfirm;
extern const char* const kConfirmFromError;
extern const char* const kConfirmLeave;
extern const char* const kConfirmReadable;
extern const char* const kRevealing;
extern const char* const kSaveFailed;
}  // namespace hints

}  // namespace tandem::detail

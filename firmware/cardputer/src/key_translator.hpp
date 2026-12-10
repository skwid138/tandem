#pragma once

// Turns Cardputer key presses into tandem::KeyEvents. Pure C++ with no
// Arduino or M5Stack dependency, so the host tests in ../host-tests cover it.
// The mapping and its reasons are in docs/keyboard.md.

#include <cstdint>
#include <optional>

#include "tandem/input.hpp"

namespace tandem::cardputer {

// The three codes the M5Cardputer library reports for one key through
// Keyboard_Class::getKeyValue(): its base, Shift and Fn layers. The values are
// the library's own: printable ASCII, or a KEY_* constant from its
// Keyboard_def.h (M5Cardputer 1.2.0, commit 2d4fa66).
struct KeyCodes {
  std::uint8_t base = 0;
  std::uint8_t shifted = 0;
  std::uint8_t fn = 0;
};

// The library's KEY_* values that matter here. KEY_OPT and KEY_NONE are both 0:
// only the Opt key has 0 as its base code, and 0 in the Fn layer means "none".
namespace m5key {
inline constexpr std::uint8_t kNone = 0x00;
inline constexpr std::uint8_t kOpt = 0x00;
inline constexpr std::uint8_t kCtrl = 0x80;
inline constexpr std::uint8_t kShift = 0x81;
inline constexpr std::uint8_t kAlt = 0x82;
inline constexpr std::uint8_t kFn = 0xff;
inline constexpr std::uint8_t kEnter = 0x28;
inline constexpr std::uint8_t kEscape = 0x29;
inline constexpr std::uint8_t kBackspace = 0x2a;
inline constexpr std::uint8_t kTab = 0x2b;
inline constexpr std::uint8_t kDelete = 0x4c;
inline constexpr std::uint8_t kRight = 0x4f;
inline constexpr std::uint8_t kLeft = 0x50;
inline constexpr std::uint8_t kDown = 0x51;
inline constexpr std::uint8_t kUp = 0x52;
}  // namespace m5key

// Neither the keyboard controller nor the library repeats a held key, so the
// adapter does it for the keys where holding is natural: the arrows and
// Backspace. Provisional values, to tune on the device [HW].
struct RepeatTiming {
  std::uint32_t delayMs = 450;
  std::uint32_t intervalMs = 70;
};

class KeyTranslator {
 public:
  explicit KeyTranslator(RepeatTiming timing = {}) : timing_(timing) {}

  // A key went down. `id` identifies the physical key (row * 14 + column).
  // Returns the event it produces, if any. Modifiers never produce one.
  std::optional<KeyEvent> press(std::uint8_t id, KeyCodes codes, std::uint32_t nowMs);

  // A key went up.
  void release(std::uint8_t id, KeyCodes codes);

  // The next auto-repeat of the held arrow or Backspace, if one is due.
  // Returns at most one event per call; a late caller gets no burst.
  std::optional<KeyEvent> repeat(std::uint32_t nowMs);

  // Forgets every held key and modifier.
  void reset();

 private:
  void setModifier(std::uint8_t base, bool down);

  RepeatTiming timing_;
  bool fn_ = false;
  bool shift_ = false;
  bool ctrl_ = false;
  bool alt_ = false;
  bool opt_ = false;

  bool repeating_ = false;
  std::uint8_t repeatId_ = 0;
  KeyEvent repeatEvent_{};
  std::uint32_t nextRepeatMs_ = 0;
};

}  // namespace tandem::cardputer

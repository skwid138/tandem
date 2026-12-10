#include "key_translator.hpp"

namespace tandem::cardputer {

namespace {

bool isModifier(std::uint8_t base) {
  return base == m5key::kFn || base == m5key::kShift || base == m5key::kCtrl || base == m5key::kAlt ||
         base == m5key::kOpt;
}

// Fn layer: the M5Cardputer library (1.2.0) gives Escape on '`', Delete on
// Backspace, F1..F12 on the number row and arrows on ; , . / . tandem::Key has
// no Delete or function keys, so those produce nothing.
std::optional<KeyEvent> fnLayer(std::uint8_t fn) {
  switch (fn) {
    case m5key::kEscape: return namedKey(Key::Escape);
    case m5key::kUp: return namedKey(Key::Up);
    case m5key::kDown: return namedKey(Key::Down);
    case m5key::kLeft: return namedKey(Key::Left);
    case m5key::kRight: return namedKey(Key::Right);
    default: return std::nullopt;
  }
}

bool repeats(const KeyEvent& e) {
  switch (e.key) {
    case Key::Up:
    case Key::Down:
    case Key::Left:
    case Key::Right:
    case Key::Backspace: return true;
    default: return false;
  }
}

// True once `now` has reached `due`, also across the 49-day wrap of millis().
bool reached(std::uint32_t now, std::uint32_t due) { return static_cast<std::int32_t>(now - due) >= 0; }

}  // namespace

void KeyTranslator::setModifier(std::uint8_t base, bool down) {
  switch (base) {
    case m5key::kFn: fn_ = down; break;
    case m5key::kShift: shift_ = down; break;
    case m5key::kCtrl: ctrl_ = down; break;
    case m5key::kAlt: alt_ = down; break;
    default: opt_ = down; break;  // m5key::kOpt
  }
  // The held key now means something else, so its repeat would be wrong.
  repeating_ = false;
}

std::optional<KeyEvent> KeyTranslator::press(std::uint8_t id, KeyCodes codes, std::uint32_t nowMs) {
  if (isModifier(codes.base)) {
    setModifier(codes.base, true);
    return std::nullopt;
  }

  std::optional<KeyEvent> event;
  if (fn_) {
    event = fnLayer(codes.fn);
  } else if (ctrl_ || alt_ || opt_) {
    // Reserved for future bindings. The library would type the Shift layer
    // here (Ctrl acts like Shift in its keysState().word), which a player
    // would not expect.
    event = std::nullopt;
  } else if (codes.base == m5key::kTab) {
    event = namedKey(Key::Tab);
  } else if (codes.base == m5key::kBackspace) {
    event = namedKey(Key::Backspace);
  } else if (codes.base == m5key::kEnter) {
    event = namedKey(Key::Enter);
  } else {
    const std::uint8_t c = shift_ ? codes.shifted : codes.base;
    if (c >= 0x20 && c <= 0x7E) {
      event = characterKey(static_cast<char>(c));
    }
  }

  if (event && repeats(*event)) {
    repeating_ = true;
    repeatId_ = id;
    repeatEvent_ = *event;
    nextRepeatMs_ = nowMs + timing_.delayMs;
  } else if (event) {
    // Any other key ends a repeat, as on a desktop keyboard.
    repeating_ = false;
  }
  return event;
}

void KeyTranslator::release(std::uint8_t id, KeyCodes codes) {
  if (isModifier(codes.base)) {
    setModifier(codes.base, false);
    return;
  }
  if (repeating_ && repeatId_ == id) {
    repeating_ = false;
  }
}

std::optional<KeyEvent> KeyTranslator::repeat(std::uint32_t nowMs) {
  if (!repeating_ || !reached(nowMs, nextRepeatMs_)) {
    return std::nullopt;
  }
  nextRepeatMs_ += timing_.intervalMs;
  if (reached(nowMs, nextRepeatMs_)) {
    // The caller was late (a slow frame or SD load): don't catch up in a burst.
    nextRepeatMs_ = nowMs + timing_.intervalMs;
  }
  return repeatEvent_;
}

void KeyTranslator::reset() {
  fn_ = shift_ = ctrl_ = alt_ = opt_ = false;
  repeating_ = false;
}

}  // namespace tandem::cardputer

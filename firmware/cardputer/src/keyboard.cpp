#include "keyboard.hpp"

#include <M5Cardputer.h>

namespace tandem::cardputer {

namespace {

// The TCA8418's INT output, open drain, low while it has something to report.
constexpr int kIntPin = 11;
// The library's speed for this chip (Adafruit_TCA8418, M5Cardputer 1.2.0).
constexpr std::uint32_t kI2cHz = 400000;
constexpr int kColumns = 14;

// The internal I2C bus (G8/G9) that M5Unified sets up for the ADV.
class InternalBus final : public Tca8418Bus {
 public:
  bool read(std::uint8_t reg, std::uint8_t& value) override {
    return M5.In_I2C.readRegister(tca8418::kAddress, reg, &value, 1, kI2cHz);
  }
  bool write(std::uint8_t reg, std::uint8_t value) override {
    return M5.In_I2C.writeRegister8(tca8418::kAddress, reg, value, kI2cHz);
  }
};

InternalBus bus;

// The base, Shift and Fn codes of the key at (x, y): M5Cardputer's own table
// (_key_value_map in Keyboard.h), which needs no reader.
KeyCodes codesAt(int x, int y) {
  Point2D_t p;
  p.x = x;
  p.y = y;
  const KeyValue_t v = M5Cardputer.Keyboard.getKeyValue(p);
  return KeyCodes{static_cast<std::uint8_t>(v.value_first), static_cast<std::uint8_t>(v.value_second),
                  static_cast<std::uint8_t>(v.value_third)};
}

}  // namespace

bool Keyboard::begin() {
  pinMode(kIntPin, INPUT);
  return configureKeypad(bus);
}

void Keyboard::poll(std::uint32_t nowMs, Handler handler) {
  const Drained d = drainKeyEvents(bus);
  if (d.overflow) {
    // Events were lost, maybe releases: forget every held key and modifier
    // rather than keep one "down" forever. Keys still held count again from
    // their next press.
    ++overflows_;
    keys_.reset();
    Serial.println("[tandem] keyboard FIFO overflowed; all keys released");
  }
  for (int i = 0; i < d.count; ++i) {
    const KeyTransition& t = d.events[i];
    const auto id = static_cast<std::uint8_t>(t.y * kColumns + t.x);
    const KeyCodes codes = codesAt(t.x, t.y);
    if (t.pressed) {
      if (const auto event = keys_.press(id, codes, nowMs)) handler(*event);
    } else {
      keys_.release(id, codes);
    }
  }
  if (const auto event = keys_.repeat(nowMs)) handler(*event);

  const bool intAsserted = digitalRead(kIntPin) == LOW;
  if (watch_.update(intAsserted || !d.ok, d.count > 0, nowMs)) {
    ++recoveries_;
    keys_.reset();
    configureKeypad(bus);
    Serial.println("[tandem] keyboard controller set up again (INT stuck or I2C failing)");
  }
}

}  // namespace tandem::cardputer

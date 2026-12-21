#include "tca8418.hpp"

namespace tandem::cardputer {

namespace reg = tca8418;

namespace {
constexpr int kRows = 7;     // ROW0-6 are wired (Cardputer-Adv schematic v1.0)
constexpr int kColumns = 8;  // COL0-7 are wired
constexpr std::uint8_t kPressed = 0x80;
constexpr std::uint8_t kKeyMask = 0x7F;
}  // namespace

std::optional<KeyTransition> decodeKeyEvent(std::uint8_t raw) {
  const int key = raw & kKeyMask;
  // 0 is "no event"; 1-80 are keypad keys; 91-114 (0x5B-0x72) are GPIO events.
  if (key < 1 || key > 80) {
    return std::nullopt;
  }
  const int row = (key - 1) / 10;
  const int column = (key - 1) % 10;
  if (row >= kRows || column >= kColumns) {
    return std::nullopt;
  }
  KeyTransition t;
  t.pressed = (raw & kPressed) != 0;
  t.x = row * 2 + (column > 3 ? 1 : 0);
  t.y = column % 4;
  return t;
}

Drained drainKeyEvents(Tca8418Bus& bus) {
  Drained d;
  std::uint8_t status = 0;
  std::uint8_t count = 0;
  // The status before the count: a loss after the status read leaves its flag
  // for the next poll (only the bits read are cleared below), and a loss
  // before it either sets the flag or fills the FIFO counted next.
  if (!bus.read(reg::kIntStat, status) || !bus.read(reg::kKeyLockEventCount, count)) {
    d.ok = false;
    return d;
  }
  const int pending = count & 0x0F;
  // A full FIFO counts as an overflow even without OVR_FLOW_INT: the
  // datasheet's erratum (SCPS215G section 8.6.4.1) can be read as raising
  // the flag only when CFG enables it. The firmware never writes CFG, which a
  // software reset of the ESP32 doesn't clear (unless the board also resets
  // the chip), so a write would carry into the next app. It runs with
  // whatever CFG it finds: 0 after power-on. Exactly ten events with none
  // lost also count: nothing stays latched, though a key still held is
  // forgotten until it is pressed again.
  d.overflow = (status & reg::kIntOverflow) != 0 || pending >= reg::kFifoDepth;
  for (int i = 0; i < pending && i < reg::kFifoDepth; ++i) {
    std::uint8_t raw = 0;
    if (!bus.read(reg::kKeyEventA, raw)) {
      d.ok = false;
      break;
    }
    if (raw == 0) {
      break;  // the FIFO is empty after all
    }
    if (const auto t = decodeKeyEvent(raw)) {
      d.events[d.count++] = *t;
    }
  }
  // Clear exactly what was set when we looked. Whether or not INT ever
  // toggled, the next poll reads the count again, so nothing can get stuck.
  if (status != 0 && !bus.write(reg::kIntStat, status)) {
    d.ok = false;
  }
  return d;
}

bool configureKeypad(Tca8418Bus& bus) {
  bool ok = bus.write(reg::kKeypadGpio1, 0x7F) && bus.write(reg::kKeypadGpio2, 0xFF) &&
            bus.write(reg::kKeypadGpio3, 0x00);
  // Empty the FIFO (at most 10 events, plus a margin for presses meanwhile).
  for (int i = 0; ok && i < 2 * reg::kFifoDepth; ++i) {
    std::uint8_t raw = 0;
    ok = bus.read(reg::kKeyEventA, raw);
    if (raw == 0) {
      break;
    }
  }
  return ok && bus.write(reg::kIntStat, reg::kIntAll);
}

bool StuckInterruptWatch::update(bool intAsserted, bool activity, std::uint32_t nowMs) {
  if (!intAsserted || activity) {
    watching_ = false;
    return false;
  }
  if (!watching_) {
    watching_ = true;
    since_ = nowMs;
    return false;
  }
  if (static_cast<std::int32_t>(nowMs - since_) >= static_cast<std::int32_t>(kStuckInterruptMs)) {
    watching_ = false;
    return true;
  }
  return false;
}

}  // namespace tandem::cardputer

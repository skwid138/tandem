#pragma once

// The Cardputer ADV's keyboard controller, TCA8418, read by polling. Pure
// C++ behind a two-call bus interface, so the host tests drive it with a fake
// chip. Why not M5Cardputer's reader: docs/keyboard.md ("Our own reader").

#include <cstdint>
#include <optional>

namespace tandem::cardputer {

namespace tca8418 {
// I2C address and registers (TI TCA8418 datasheet, Rev. G, 2018).
inline constexpr std::uint8_t kAddress = 0x34;
inline constexpr std::uint8_t kConfig = 0x01;
inline constexpr std::uint8_t kIntStat = 0x02;
inline constexpr std::uint8_t kKeyLockEventCount = 0x03;  // bits 0-3: events in the FIFO
inline constexpr std::uint8_t kKeyEventA = 0x04;          // reading pops the FIFO
inline constexpr std::uint8_t kKeypadGpio1 = 0x1D;        // ROW0-7 as keypad
inline constexpr std::uint8_t kKeypadGpio2 = 0x1E;        // COL0-7 as keypad
inline constexpr std::uint8_t kKeypadGpio3 = 0x1F;        // COL8-9 as keypad
// INT_STAT bits; writing 1 clears a bit.
inline constexpr std::uint8_t kIntKey = 0x01;
inline constexpr std::uint8_t kIntOverflow = 0x08;
inline constexpr std::uint8_t kIntAll = 0x1F;
inline constexpr int kFifoDepth = 10;
}  // namespace tca8418

class Tca8418Bus {
 public:
  virtual ~Tca8418Bus() = default;
  virtual bool read(std::uint8_t reg, std::uint8_t& value) = 0;
  virtual bool write(std::uint8_t reg, std::uint8_t value) = 0;
};

// A key going down or up, at its position on the printed 4 x 14 grid.
struct KeyTransition {
  bool pressed = false;
  int x = 0;  // column, 0-13
  int y = 0;  // row, 0-3
};

// Decodes one KEY_EVENT byte (bit 7 set: pressed; bits 0-6: key number
// row * 10 + column + 1) and maps the chip's 7 x 8 matrix to the printed
// grid exactly as M5Cardputer 1.2.0 does (TCA8418KeyboardReader::remap:
// x = 2 * row + (column > 3), y = column % 4). Nothing for "no event", GPIO
// events and keys outside the wired matrix.
std::optional<KeyTransition> decodeKeyEvent(std::uint8_t raw);

struct Drained {
  bool ok = true;         // false: an I2C transfer failed
  bool overflow = false;  // OVR_FLOW_INT or a full FIFO: events may have been lost
  int count = 0;
  KeyTransition events[tca8418::kFifoDepth];
};

// One poll: reads the event count and pops that many events (the whole
// FIFO, at most 10), then clears whatever interrupt status was set. Called
// on every loop pass, so it never depends on the INT line.
Drained drainKeyEvents(Tca8418Bus& bus);

// Sets ROW0-6 and COL0-7 as the keypad, empties the FIFO and clears the
// interrupt status. Returns false if an I2C transfer failed.
bool configureKeypad(Tca8418Bus& bus);

// How long the INT line may stay asserted while polls find nothing before
// the chip is set up again.
inline constexpr std::uint32_t kStuckInterruptMs = 500;

// Recovery for a controller that holds INT (G11) low without reporting
// anything: a state polling alone wouldn't clear. update() is called once
// per poll; it returns true when the caller should run configureKeypad().
class StuckInterruptWatch {
 public:
  bool update(bool intAsserted, bool activity, std::uint32_t nowMs);

 private:
  bool watching_ = false;
  std::uint32_t since_ = 0;
};

}  // namespace tandem::cardputer

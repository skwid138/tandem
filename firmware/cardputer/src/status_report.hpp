#pragma once

// Status lines on the USB serial console, for hardware validation: heap,
// loop-task stack and frame timing in a stable key=value format. The format:
// firmware/cardputer/README.md ("Status lines"); what the numbers mean:
// docs/hardware-session-1.md. Pure C++, covered by the host tests: the
// firmware supplies the readings and the serial port.
//
// Nothing here allocates. A line is formatted into the reporter's own buffer
// and written only if the port can take all of it at once, so a host that
// stopped reading can never stall the game (Arduino's HWCDC::write() waits up
// to about 2 s once its buffer is full while USB is connected).

#include <cstddef>
#include <cstdint>

namespace tandem::cardputer {

// Durations in microseconds within one reporting window.
class DurationWindow {
 public:
  void add(std::uint32_t us);
  std::uint32_t count() const { return count_; }
  // Rounded down; 0 for an empty window.
  std::uint32_t average() const;
  std::uint32_t max() const { return max_; }
  void clear();

 private:
  std::uint32_t count_ = 0;
  std::uint64_t sum_ = 0;
  std::uint32_t max_ = 0;
};

// What the firmware measures when a line is due.
struct DeviceReadings {
  std::uint32_t heapTotal = 0;     // internal 8-bit heap: all regions
  std::uint32_t heapFree = 0;      // free now
  std::uint32_t heapLargest = 0;   // largest block one allocation could get now
  std::uint32_t heapMin = 0;       // lowest free since boot
  std::uint32_t stackFreeMin = 0;  // loop task: bytes never touched since it started
  std::uint32_t flashRefused = 0;  // flash writes refused by flash_guard
  std::uint32_t formatsRefused = 0;
};

enum class StatusEvent : std::uint8_t {
  Boot,   // after the frame buffer is allocated
  Start,  // the game was created: the adventure (and maybe a role) loaded
  Slow,   // a key took at least kSlowKeyUs: a role load, a save
  Play,   // every kPeriodMs while playing
  Ask,    // a byte arrived on the serial port
};

struct StatusSample {
  StatusEvent event = StatusEvent::Boot;
  std::uint32_t uptimeMs = 0;
  DeviceReadings readings;
  std::uint32_t stackSize = 0;
  // The current window (since the game started or the last play line).
  std::uint32_t frames = 0;
  std::uint32_t pushAvgUs = 0;
  std::uint32_t pushMaxUs = 0;
  std::uint32_t renderAvgUs = 0;
  std::uint32_t renderMaxUs = 0;
  std::uint32_t keyMaxUs = 0;
  // The key that caused a Slow line; 0 otherwise.
  std::uint32_t keyUs = 0;
  // Lines not written since boot because the port had no room.
  std::uint32_t dropped = 0;
  // The firmware version, so every line names the build that measured it.
  const char* firmware = "";
  // A number drawn at boot, the same on every line of one run: a log that
  // shows a new one shows a restart, and an ask's replay keeps the old one.
  std::uint32_t bootId = 0;
  // Why the chip last reset (esp_reset_reason: poweron, sw, panic, ...).
  const char* reset = "unknown";
  // The display's size once its rotation is set, as the panel driver reports
  // it; 0 until the firmware sets it. The engine draws 240 x 135, so any other
  // size means the picture is turned or clipped. 16 bits keep the longest
  // possible line within kLineCapacity.
  std::uint16_t displayWidth = 0;
  std::uint16_t displayHeight = 0;
};

// Writes the line for `s`, ending in '\n', into `buf`. Returns its length,
// or 0 if it does not fit in `cap` bytes.
std::size_t formatStatusLine(const StatusSample& s, char* buf, std::size_t cap);

// The serial port, as far as status lines need it.
class LineSink {
 public:
  virtual ~LineSink() = default;
  // Bytes that write() can take now without waiting.
  virtual std::size_t room() = 0;
  virtual void write(const char* data, std::size_t size) = 0;
};

class StatusReporter {
 public:
  // A play line every 10 s while playing.
  static constexpr std::uint32_t kPeriodMs = 10000;
  // A key handled slower than this gets its own line (20 ms is more than a
  // frame at the 30 fps cap; only file access takes that long).
  static constexpr std::uint32_t kSlowKeyUs = 20000;
  // Longer than the longest possible line (a host test checks).
  static constexpr std::size_t kLineCapacity = 512;

  using Reader = DeviceReadings (*)();

  StatusReporter(LineSink& sink, Reader read, std::uint32_t stackSize, const char* firmware)
      : sink_(sink), read_(read), stackSize_(stackSize), firmware_(firmware) {}

  // This run's boot id and reset reason, for every line from now on. Called
  // once, before boot(). `reset` must outlive the reporter.
  void setBoot(std::uint32_t bootId, const char* reset) {
    bootId_ = bootId;
    reset_ = reset;
  }

  // The display's size after its rotation is set, for every line from now on.
  // Called once, before boot().
  void setDisplay(std::uint16_t width, std::uint16_t height) {
    displayWidth_ = width;
    displayHeight_ = height;
  }

  // A Boot line; kept for replay.
  void boot(std::uint32_t nowMs);
  // A Start line; kept for replay. Starts a new window and period.
  void started(std::uint32_t nowMs);
  // One frame rendered and pushed to the panel.
  void frame(std::uint32_t renderUs, std::uint32_t pushUs);
  // One key handled by the game; a Slow line if it took kSlowKeyUs or more.
  void key(std::uint32_t nowMs, std::uint32_t us);
  // Every loop pass. While `playing`, a Play line once kPeriodMs have passed
  // (then a new window). If `asked`: the kept Boot and Start lines again, then
  // an Ask line, so a console opened late still gets the startup figures.
  void poll(std::uint32_t nowMs, bool playing, bool asked);

  std::uint32_t dropped() const { return dropped_; }

 private:
  StatusSample sample(StatusEvent event, std::uint32_t nowMs, std::uint32_t keyUs) const;
  void emit(const StatusSample& s);
  void clearWindow();

  LineSink& sink_;
  Reader read_;
  std::uint32_t stackSize_;
  const char* firmware_;
  std::uint32_t bootId_ = 0;
  const char* reset_ = "unknown";
  std::uint16_t displayWidth_ = 0;
  std::uint16_t displayHeight_ = 0;
  DurationWindow render_;
  DurationWindow push_;
  std::uint32_t keyMaxUs_ = 0;
  std::uint32_t periodStartMs_ = 0;
  std::uint32_t dropped_ = 0;
  StatusSample boot_;
  StatusSample start_;
  bool haveBoot_ = false;
  bool haveStart_ = false;
  char line_[kLineCapacity] = {};
};

}  // namespace tandem::cardputer

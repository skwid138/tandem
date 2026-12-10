#pragma once

#include <cstdint>

namespace tandem::desktop {

// The default gap between presents: at most about 30 a second.
inline constexpr std::uint32_t kDefaultPresentIntervalMs = 33;

// Decides when the simulator may present. While the typewriter reveals text a
// game wants a new frame every few milliseconds; presenting each one would
// mirror one SPI push per character on the device (review finding A5). The
// pacer allows a present only once `intervalMs` has passed since the last one.
// It never drops the last state: whatever is still pending is presented as
// soon as the interval allows, also after the changes have stopped.
class PresentPacer {
 public:
  explicit PresentPacer(std::uint32_t intervalMs = kDefaultPresentIntervalMs) : intervalMs_(intervalMs) {}

  // True if something waiting to be shown (`pending`) may be presented at
  // `nowMs`. The first present is always allowed.
  bool mayPresent(std::uint64_t nowMs, bool pending) const;

  // Records a present at `nowMs`.
  void presented(std::uint64_t nowMs);

  // How long the main loop may sleep before the next present is due: the time
  // left in the interval while something is pending, otherwise `idleWaitMs`.
  // Never more than `idleWaitMs`.
  std::uint32_t waitMs(std::uint64_t nowMs, bool pending, std::uint32_t idleWaitMs) const;

  std::uint32_t intervalMs() const { return intervalMs_; }

 private:
  std::uint32_t intervalMs_;
  bool presentedOnce_ = false;
  std::uint64_t lastPresentMs_ = 0;
};

}  // namespace tandem::desktop

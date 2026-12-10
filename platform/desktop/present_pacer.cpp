#include "present_pacer.hpp"

#include <algorithm>

namespace tandem::desktop {

namespace {
// Milliseconds since the last present; a clock that went backwards counts as
// a full interval, so a present is never held back indefinitely.
std::uint64_t sinceLast(std::uint64_t nowMs, std::uint64_t lastMs, std::uint32_t intervalMs) {
  return nowMs >= lastMs ? nowMs - lastMs : intervalMs;
}
}  // namespace

bool PresentPacer::mayPresent(std::uint64_t nowMs, bool pending) const {
  if (!pending) {
    return false;
  }
  return !presentedOnce_ || sinceLast(nowMs, lastPresentMs_, intervalMs_) >= intervalMs_;
}

void PresentPacer::presented(std::uint64_t nowMs) {
  presentedOnce_ = true;
  lastPresentMs_ = nowMs;
}

std::uint32_t PresentPacer::waitMs(std::uint64_t nowMs, bool pending, std::uint32_t idleWaitMs) const {
  if (!pending) {
    return idleWaitMs;
  }
  if (mayPresent(nowMs, pending)) {
    return 0;
  }
  const std::uint64_t left = intervalMs_ - sinceLast(nowMs, lastPresentMs_, intervalMs_);
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(left, idleWaitMs));
}

}  // namespace tandem::desktop

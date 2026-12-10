#pragma once

#include <cstdint>

namespace tandem::cardputer {

// The longest step the engine is ever ticked by. A stall (an SD load, a
// paused screen) then advances animations by at most this much.
inline constexpr std::uint32_t kMaxTickMs = 1000;

// Milliseconds from `last` to `now`, across the 49-day wrap of millis().
// Zero if `last` is after `now`: startGame() can set the last tick after
// the loop read `now`.
inline std::uint32_t tickDelta(std::uint32_t now, std::uint32_t last) {
  const auto diff = static_cast<std::int32_t>(now - last);
  if (diff <= 0) {
    return 0;
  }
  const auto ms = static_cast<std::uint32_t>(diff);
  return ms < kMaxTickMs ? ms : kMaxTickMs;
}

}  // namespace tandem::cardputer

#include <doctest.h>

#include "loop_timing.hpp"

using tandem::cardputer::kMaxTickMs;
using tandem::cardputer::tickDelta;

TEST_CASE("tick delta is the time since the last tick") {
  CHECK(tickDelta(1005, 1000) == 5);
  CHECK(tickDelta(1000, 1000) == 0);
}

TEST_CASE("a last tick after now gives zero, not a wrapped huge delta") {
  // startGame() sets the last tick from millis() after the loop read `now`
  // (review 2, C3): 1000 - 1003 must not become 4,294,967,293.
  CHECK(tickDelta(1000, 1003) == 0);
}

TEST_CASE("the millisecond counter wrapping is handled") {
  CHECK(tickDelta(4, 0xFFFFFFFAu) == 10);
}

TEST_CASE("a long stall is capped") {
  CHECK(tickDelta(100000, 1000) == kMaxTickMs);
}

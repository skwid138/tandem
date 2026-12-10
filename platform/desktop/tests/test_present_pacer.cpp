#include <doctest.h>

#include "present_pacer.hpp"

using tandem::desktop::kDefaultPresentIntervalMs;
using tandem::desktop::PresentPacer;

TEST_CASE("by default at most about 30 presents a second") {
  CHECK(kDefaultPresentIntervalMs == 33);
  CHECK(PresentPacer().intervalMs() == 33);
}

TEST_CASE("nothing pending, nothing presented") {
  PresentPacer pacer(33);
  CHECK_FALSE(pacer.mayPresent(0, false));
  CHECK_FALSE(pacer.mayPresent(100000, false));
}

TEST_CASE("the first present is immediate, later ones wait for the interval") {
  PresentPacer pacer(33);
  CHECK(pacer.mayPresent(5000, true));
  pacer.presented(5000);
  CHECK_FALSE(pacer.mayPresent(5000, true));
  CHECK_FALSE(pacer.mayPresent(5032, true));
  CHECK(pacer.mayPresent(5033, true));
  CHECK(pacer.mayPresent(9000, true));
}

TEST_CASE("a continuous animation is presented once per interval") {
  // A typewriter asking for a frame every 16 ms for one second.
  PresentPacer pacer(33);
  int presents = 0;
  for (std::uint64_t now = 0; now <= 1000; now += 16) {
    if (pacer.mayPresent(now, true)) {
      pacer.presented(now);
      ++presents;
    }
  }
  CHECK(presents >= 20);
  CHECK(presents <= 31);
}

TEST_CASE("the final state is presented after the changes stop") {
  // The last change arrives 10 ms after a present and nothing follows; it
  // stays pending and goes out once the interval is up.
  PresentPacer pacer(33);
  pacer.presented(1000);
  bool pending = true;  // set at 1010
  std::uint64_t shownAt = 0;
  for (std::uint64_t now = 1010; now <= 1100 && pending; ++now) {
    if (pacer.mayPresent(now, pending)) {
      pacer.presented(now);
      pending = false;
      shownAt = now;
    }
  }
  CHECK_FALSE(pending);
  CHECK(shownAt == 1033);
}

TEST_CASE("the loop sleeps only until the next present is due") {
  PresentPacer pacer(33);
  CHECK(pacer.waitMs(0, false, 16) == 16);  // idle
  CHECK(pacer.waitMs(0, true, 16) == 0);    // first present: now
  pacer.presented(100);
  CHECK(pacer.waitMs(100, false, 16) == 16);
  CHECK(pacer.waitMs(100, true, 16) == 16);  // 33 left, capped at the idle wait
  CHECK(pacer.waitMs(125, true, 16) == 8);
  CHECK(pacer.waitMs(133, true, 16) == 0);
  CHECK(pacer.waitMs(500, true, 16) == 0);
}

TEST_CASE("an interval of zero presents every pending frame") {
  PresentPacer pacer(0);
  pacer.presented(10);
  CHECK(pacer.mayPresent(10, true));
  CHECK(pacer.waitMs(10, true, 16) == 0);
}

TEST_CASE("a clock that went backwards doesn't hold presents back") {
  PresentPacer pacer(33);
  pacer.presented(1000);
  CHECK(pacer.mayPresent(900, true));
  CHECK(pacer.waitMs(900, true, 16) == 0);
}

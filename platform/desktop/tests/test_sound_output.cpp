// The simulator's sound: what is testable without an audio device. The
// option, the key, how much to queue and how views map to channels.

#include <doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "key_mapping.hpp"
#include "sim_options.hpp"
#include "sound_output.hpp"

using namespace tandem::desktop;

TEST_CASE("sound is off unless --sound asks for it, and takes no value") {
  CHECK_FALSE(parseSimOptions({}).options.sound);
  const auto on = parseSimOptions({"--sound", "--scale", "2"});
  REQUIRE(on.status == SimOptionsResult::Status::Run);
  CHECK(on.options.sound);
  CHECK(on.options.scale == 2);
  const auto valued = parseSimOptions({"--sound=yes"});
  CHECK(valued.status == SimOptionsResult::Status::UsageError);
  CHECK(valued.error.find("--sound") != std::string::npos);
  CHECK(std::string(kSimHelp).find("--sound") != std::string::npos);
  CHECK(std::string(kSimHelp).find("F10") != std::string::npos);
}

TEST_CASE("F10 toggles sound, and holding it doesn't repeat") {
  CHECK(simCommandFor(SDLK_F10, KMOD_NONE, false) == SimCommand::ToggleSound);
  CHECK(simCommandFor(SDLK_F10, KMOD_SHIFT, false) == SimCommand::ToggleSound);
  CHECK(simCommandFor(SDLK_F10, KMOD_NONE, true) == SimCommand::None);
  CHECK_FALSE(gameKeyFor(SDLK_F10, KMOD_NONE).has_value());
}

TEST_CASE("audio is queued only while a cue plays, up to the target") {
  CHECK(framesToQueue(0, 2400, true) == 2400);
  CHECK(framesToQueue(1000, 2400, true) == 1400);
  CHECK(framesToQueue(2400, 2400, true) == 0);
  CHECK(framesToQueue(5000, 2400, true) == 0);
  CHECK(framesToQueue(0, 2400, false) == 0);
  CHECK(framesToQueue(100, 2400, false) == 0);
}

TEST_CASE("the left view plays on the left, the right view on the right") {
  const std::int16_t left[3] = {1, 2, 3};
  const std::int16_t right[3] = {-1, -2, -3};
  std::int16_t out[6] = {};
  interleave(left, right, 3, out);
  CHECK(std::vector<std::int16_t>(out, out + 6) == std::vector<std::int16_t>{1, -1, 2, -2, 3, -3});
  // One view: both ears.
  interleave(left, nullptr, 3, out);
  CHECK(std::vector<std::int16_t>(out, out + 6) == std::vector<std::int16_t>{1, 1, 2, 2, 3, 3});
}

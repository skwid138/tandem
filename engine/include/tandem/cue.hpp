#pragma once

#include <cstddef>
#include <cstdint>

namespace tandem {

// A sound the game would like to make: neutral, without a payload, and never
// the only signal. Each cue goes with something the screen shows, so a player
// who can't hear it, or who turned sound off, misses nothing. A platform
// decides what a cue sounds like (CueVoice in tandem/sound.hpp renders the
// engine's own sounds) or plays nothing. Game::takeCues() hands them out.
// Research and design: docs/research/audio.md.
enum class Cue : std::uint8_t {
  Reveal,     // the typewriter showed more text; at most one per 50 ms of reveal time
  Keystroke,  // a character was typed or erased at a prompt
  Move,       // the selection or the scroll position moved
  Select,     // a key opened another screen: a choice, a confirmation, continuing
  Back,       // Back/Escape left a screen, a menu or a prompt
  Accepted,   // a prompt's answer was accepted
  Rejected,   // a prompt's answer was rejected
  Ending,     // an action led to an ending scene, which is now on screen
  Problem,    // an error was shown (a load, a retry or a restart failed), or saving failed (the footer says so)
};

inline constexpr std::size_t kCueCount = 9;

// Stable lowercase names ("reveal", "keystroke", ...) for JSON and logs.
const char* cueName(Cue cue);

}  // namespace tandem

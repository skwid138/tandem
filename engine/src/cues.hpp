#pragma once

// How the Game decides which cues to queue (tandem/cue.hpp): a fixed ring, a
// pacer for the typewriter, and the rule that turns what one key press
// visibly changed into cues. Kept out of game.cpp so the rules are testable
// on their own. Design: docs/research/audio.md.

#include <cstddef>
#include <cstdint>

#include "tandem/cue.hpp"

namespace tandem::detail {

// The Game's pending cues. A fixed ring, so queueing never allocates. A
// platform that never drains loses only cues that came after the ring filled.
class CueQueue {
 public:
  static constexpr std::size_t kCapacity = 16;

  // Queues `cue`; when the ring is full, the new cue is dropped and counted.
  void push(Cue cue);
  // Moves up to `capacity` cues, oldest first, into `out`; returns how many.
  std::size_t take(Cue* out, std::size_t capacity);

  std::size_t size() const { return count_; }
  // Cues offered since construction, kept or dropped.
  std::uint32_t offered() const { return offered_; }
  std::uint32_t dropped() const { return dropped_; }

 private:
  Cue ring_[kCapacity] = {};
  std::size_t head_ = 0;  // the oldest cue
  std::size_t count_ = 0;
  std::uint32_t offered_ = 0;
  std::uint32_t dropped_ = 0;
};

// Reveal cues at most this often, in reveal time.
inline constexpr std::uint64_t kRevealCueIntervalMs = 50;

// Paces Reveal cues by the typewriter's own clock, not by ticks, so the rate
// doesn't depend on how often a platform ticks, and a test sees exactly the
// cues a device would.
class RevealPacer {
 public:
  // A new reveal begins at reveal time 0.
  void restart() { next_ = 0; }
  // Called when the typewriter has shown more text, `revealMs` into the
  // reveal. True when a Reveal cue is due.
  bool due(std::uint64_t revealMs);

 private:
  std::uint64_t next_ = 0;
};

// What a player can see change with one key press, taken before and after
// the Game handles the key.
struct KeyMark {
  std::uint8_t screen = 0;  // an opaque screen id: only compared
  // How many errors the Game has shown: a load, a retry or a restart that
  // failed. Returning to an error already shown (from its menu) doesn't
  // count.
  std::uint32_t errorsShown = 0;
  bool ending = false;      // the ending screen
  // A message after an action that moves the player: continuing enters the
  // new scene.
  bool messageMoves = false;
  bool confirming = false;  // the menu asks to confirm a restart
  bool saveFailed = false;
  int scene = -1;  // the role's current scene, -1 while no role is loaded
  int selected = 0;
  int scroll = 0;
  std::uint8_t inputLength = 0;
};

inline constexpr std::size_t kMaxKeyCues = 2;

// The cues one key press makes from what it visibly changed, after the cues
// the Game queued itself while handling it (Accepted, Rejected):
// - Problem when an error was shown (a load, a retry from the error screen
//   or a restart failed) or saving newly failed;
// - Ending when an action's outcome reached an ending screen;
// - then, only if nothing was queued for this key yet, at most one of:
//   Select or Back (`backKey`) when the screen or the menu's confirmation
//   changed, Keystroke when the prompt's input changed, Move when the
//   selection or the scroll position moved.
// Writes up to kMaxKeyCues cues to `out` and returns how many.
std::size_t cuesForKey(const KeyMark& before, const KeyMark& after, bool backKey, bool queuedByKey,
                       Cue out[kMaxKeyCues]);

}  // namespace tandem::detail

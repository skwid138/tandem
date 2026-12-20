#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <SDL.h>

#include "tandem/cue.hpp"
#include "tandem/sound.hpp"

namespace tandem::desktop {

// The simulator's sound: one CueVoice per view, so each view sounds like its
// own device (the samples are the engine's, the same as the device would
// play). Two views play in stereo, the left player's in the left channel and
// the right player's in the right; one view plays in both. SDL's queue API is
// fed from the main thread, so game state is never touched from SDL's audio
// thread and no locks are needed.

inline constexpr std::uint32_t kSoundSampleRate = CueVoice::kDefaultSampleRate;
// How far ahead audio is queued while a cue plays: enough to cover a slow
// frame (the loop runs at least every 16 ms), short enough to keep a new
// cue's delay small.
inline constexpr std::size_t kSoundQueueFrames = kSoundSampleRate / 20;  // 50 ms

// Stereo frames to queue so that `queuedFrames` reaches `targetFrames` while
// a voice plays; none while every voice is idle, so a new cue never waits
// behind queued silence.
std::size_t framesToQueue(std::size_t queuedFrames, std::size_t targetFrames, bool anyActive);

// Interleaves two mono channels into `out` (2 * frames samples). A null
// `right` copies `left` to both channels.
void interleave(const std::int16_t* left, const std::int16_t* right, std::size_t frames, std::int16_t* out);

class SoundOutput {
 public:
  // Starts SDL's audio subsystem and opens the default output device for
  // `views` voices. Returns null and sets `error` if either fails.
  static std::unique_ptr<SoundOutput> open(std::size_t views, std::string& error);
  // Closes the device and stops the audio subsystem.
  ~SoundOutput();
  SoundOutput(const SoundOutput&) = delete;
  SoundOutput& operator=(const SoundOutput&) = delete;

  // Plays `cue` in `view`'s voice (CueVoice decides whether it replaces the
  // cue playing there).
  void cue(std::size_t view, Cue cue);
  // Tops up SDL's queue (framesToQueue). Call once per main-loop pass.
  void update();
  // Bytes waiting in SDL's queue.
  std::uint32_t queuedBytes() const;
  // Whether `view`'s voice still has a cue, or its fade, to render: false
  // for a view without a voice. Read-only, for tests: unlike queuedBytes(),
  // which the device drains in real time, it changes only as update()
  // renders, so a test can tell which voice a cue went to however slow the
  // machine is.
  bool voiceActive(std::size_t view) const;

 private:
  SoundOutput(SDL_AudioDeviceID device, std::size_t views);

  SDL_AudioDeviceID device_;
  std::vector<CueVoice> voices_;
};

}  // namespace tandem::desktop

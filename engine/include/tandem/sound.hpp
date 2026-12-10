#pragma once

#include <cstddef>
#include <cstdint>

#include "tandem/cue.hpp"

namespace tandem {

// How loud cues play. Off plays nothing.
enum class SoundLevel : std::uint8_t { Off, Quiet, Normal, Loud };

// How much a cue matters when cues compete for the one voice: higher wins.
int cuePriority(Cue cue);

// How long `cue` sounds at `sampleRate` (clamped as CueVoice clamps it), in
// samples.
std::size_t cueLength(Cue cue, std::uint32_t sampleRate);

// The largest magnitude any sample reaches at `level`. Loud stays at half of
// full scale: the device's codec drives headphones directly.
std::int16_t peakFor(SoundLevel level);

// The engine's own sounds for its cues: one voice rendering 16-bit mono PCM.
// As the engine draws every frame so that the simulator shows the device's
// pixels (ADR-0002), it renders cue sounds so that both play the same
// samples. A platform only moves the samples to its audio output.
//
// Integer arithmetic only, no clock and no randomness beyond a fixed-seed
// noise generator: every compiler and target produces the same samples,
// which host tests pin. A cue is at most 500 ms of short tones or noise with
// a fade at both ends of every note, so nothing clicks. A new cue replaces
// the one playing if it matters at least as much (cuePriority), and the old
// one fades out over a quarter of a millisecond instead of stopping dead.
//
// Holds no heap memory and never allocates, so a device may render from an
// audio task. It is not thread-safe: one task owns a voice.
class CueVoice {
 public:
  static constexpr std::uint32_t kDefaultSampleRate = 48000;
  static constexpr std::uint32_t kMinSampleRate = 8000;
  static constexpr std::uint32_t kMaxSampleRate = 96000;

  // `sampleRate` is clamped to [kMinSampleRate, kMaxSampleRate].
  explicit CueVoice(std::uint32_t sampleRate = kDefaultSampleRate, SoundLevel level = SoundLevel::Normal);

  std::uint32_t sampleRate() const { return rate_; }
  SoundLevel level() const { return level_; }
  // Off silences the voice at once (with the short fade). Another level
  // applies from the next cue.
  void setLevel(SoundLevel level);

  // Starts `cue` from its beginning. Returns false, and changes nothing, when
  // the level is Off or a cue with a higher cuePriority is playing.
  bool start(Cue cue);
  // Ends the cue playing, with the short fade.
  void stop();
  // True while a cue or its fade still has samples to play.
  bool active() const { return playing_ || fadeLeft_ > 0; }

  // Writes `count` samples to `out`: the cue, then silence. Returns how many
  // of them belong to the cue or a fade; the rest are zero.
  std::size_t render(std::int16_t* out, std::size_t count);

 private:
  void beginNote();
  std::int16_t next();

  std::uint32_t rate_;
  SoundLevel level_;
  std::uint32_t fadeLength_;

  bool playing_ = false;
  Cue cue_ = Cue::Reveal;
  std::uint8_t note_ = 0;
  std::uint32_t noteLength_ = 0;
  std::uint32_t position_ = 0;  // within the note
  std::uint32_t attack_ = 0;
  std::uint32_t release_ = 0;
  std::uint32_t phase_ = 0;
  std::uint32_t step_ = 0;
  std::uint16_t noise_ = 0;
  std::int32_t gain_ = 0;  // Q15: the cue's gain times the level's
  std::int32_t peak_ = 0;

  // The fade of a cue that was replaced or stopped: from `fadeFrom_` to zero.
  std::int32_t last_ = 0;
  std::int32_t fadeFrom_ = 0;
  std::uint32_t fadeLeft_ = 0;
};

}  // namespace tandem

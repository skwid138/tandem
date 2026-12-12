#include "tandem/sound.hpp"

#include <algorithm>

namespace tandem {

namespace {

// Full scale for a waveform and unity for gains and envelopes: Q15.
constexpr std::int32_t kFull = 32767;
constexpr std::int32_t kUnity = 32768;

enum class Wave : std::uint8_t { Square, Triangle, Noise };

struct Note {
  Wave wave;
  std::uint16_t hz;  // ignored for noise
  std::uint32_t us;
};

// A cue's sound: up to four notes, each with the same fade-in and fade-out
// (clamped to half the note), at a gain in Q15. The tones are the notes of
// a C major chord and a few neighbours; the owner tunes these by ear
// (docs/research/audio.md). Square waves sound much louder than triangles
// at the same gain, so they get less.
struct Recipe {
  std::int32_t gain;
  std::uint32_t attackUs;
  std::uint32_t releaseUs;
  std::uint8_t noteCount;
  Note notes[4];
};

// Every attack is at least kFadeUs, so a cue that starts while the previous
// one fades out never adds up beyond the peak.
constexpr std::uint32_t kFadeUs = 250;

// Indexed by Cue.
constexpr Recipe kRecipes[kCueCount] = {
    // Reveal: a soft tick of noise.
    {11469, 300, 3000, 1, {{Wave::Noise, 0, 4000}}},
    // Keystroke: a slightly longer, firmer tick.
    {16384, 300, 5000, 1, {{Wave::Noise, 0, 7000}}},
    // Move: a short high blip.
    {26214, 1000, 9000, 1, {{Wave::Triangle, 1568, 14000}}},
    // Select: up a fifth.
    {29491, 1500, 15000, 2, {{Wave::Triangle, 880, 35000}, {Wave::Triangle, 1319, 45000}}},
    // Back: down a fifth.
    {29491, 1500, 15000, 2, {{Wave::Triangle, 1319, 35000}, {Wave::Triangle, 880, 45000}}},
    // Accepted: a rising major triad.
    {32767,
     2000,
     30000,
     3,
     {{Wave::Triangle, 523, 70000}, {Wave::Triangle, 659, 70000}, {Wave::Triangle, 784, 150000}}},
    // Rejected: two low notes, falling.
    {14746, 2000, 40000, 2, {{Wave::Square, 220, 90000}, {Wave::Square, 185, 170000}}},
    // Ending: the triad and the octave.
    {32767,
     2000,
     60000,
     4,
     {{Wave::Triangle, 523, 80000},
      {Wave::Triangle, 659, 80000},
      {Wave::Triangle, 784, 80000},
      {Wave::Triangle, 1047, 240000}}},
    // Problem: a low double buzz.
    {14746, 2000, 40000, 2, {{Wave::Square, 165, 60000}, {Wave::Square, 131, 160000}}},
};

constexpr bool attacksCoverTheFade() {
  for (const Recipe& r : kRecipes) {
    if (r.attackUs < kFadeUs) {
      return false;
    }
  }
  return true;
}
static_assert(attacksCoverTheFade(), "an attack shorter than the fade lets two cues add up beyond the peak");

constexpr std::int32_t kLevelGain[] = {0, 3932, 8192, 16384};  // Off, Quiet, Normal, Loud (Q15)

constexpr std::uint16_t kNoiseSeed = 0xACE1;

std::uint32_t clampRate(std::uint32_t rate) {
  return std::clamp(rate, CueVoice::kMinSampleRate, CueVoice::kMaxSampleRate);
}

std::uint32_t samplesFor(std::uint32_t us, std::uint32_t rate) {
  return static_cast<std::uint32_t>(static_cast<std::uint64_t>(us) * rate / 1000000u);
}

std::int32_t levelGain(SoundLevel level) { return kLevelGain[static_cast<std::size_t>(level)]; }

const Recipe& recipeFor(Cue cue) { return kRecipes[static_cast<std::size_t>(cue)]; }

std::int32_t clampTo(std::int32_t v, std::int32_t limit) { return std::clamp(v, -limit, limit); }

}  // namespace

int cuePriority(Cue cue) {
  switch (cue) {
    case Cue::Reveal:
      return 1;
    case Cue::Keystroke:
      return 2;
    case Cue::Move:
      return 3;
    case Cue::Select:
    case Cue::Back:
      return 4;
    case Cue::Accepted:
    case Cue::Rejected:
      return 6;
    case Cue::Ending:
      return 7;
    case Cue::Problem:
      return 8;
  }
  return 0;
}

std::size_t cueLength(Cue cue, std::uint32_t sampleRate) {
  const std::uint32_t rate = clampRate(sampleRate);
  const Recipe& r = recipeFor(cue);
  std::size_t total = 0;
  for (std::uint8_t i = 0; i < r.noteCount; ++i) {
    total += std::max<std::uint32_t>(1, samplesFor(r.notes[i].us, rate));
  }
  return total;
}

std::int16_t peakFor(SoundLevel level) {
  return static_cast<std::int16_t>(kFull * levelGain(level) / kUnity);
}

CueVoice::CueVoice(std::uint32_t sampleRate, SoundLevel level)
    : rate_(clampRate(sampleRate)),
      level_(level),
      fadeLength_(std::max<std::uint32_t>(1, samplesFor(kFadeUs, rate_))) {}

void CueVoice::setLevel(SoundLevel level) {
  level_ = level;
  if (level == SoundLevel::Off) {
    stop();
  }
}

bool CueVoice::start(Cue cue) {
  if (level_ == SoundLevel::Off) {
    return false;
  }
  if (playing_ && cuePriority(cue) < cuePriority(cue_)) {
    return false;
  }
  stop();  // the cue playing, if any, fades out under the new one
  cue_ = cue;
  playing_ = true;
  gain_ = recipeFor(cue).gain * levelGain(level_) / kUnity;
  peak_ = peakFor(level_);
  note_ = 0;
  beginNote();
  return true;
}

void CueVoice::stop() {
  if (playing_) {
    playing_ = false;
    fadeFrom_ = last_;
    fadeLeft_ = fadeLength_;
  }
  last_ = 0;
}

void CueVoice::beginNote() {
  const Recipe& r = recipeFor(cue_);
  const Note& n = r.notes[note_];
  noteLength_ = std::max<std::uint32_t>(1, samplesFor(n.us, rate_));
  attack_ = std::min(samplesFor(r.attackUs, rate_), noteLength_ / 2);
  release_ = std::min(samplesFor(r.releaseUs, rate_), noteLength_ / 2);
  position_ = 0;
  // A triangle starts a quarter cycle in, at its zero crossing.
  phase_ = n.wave == Wave::Triangle ? 0x40000000u : 0u;
  step_ = static_cast<std::uint32_t>((static_cast<std::uint64_t>(n.hz) << 32) / rate_);
  noise_ = kNoiseSeed;
}

// The next sample of the cue playing; moves on to the next note or ends.
std::int16_t CueVoice::next() {
  const Note& n = recipeFor(cue_).notes[note_];
  std::int32_t wave = 0;
  switch (n.wave) {
    case Wave::Square:
      wave = phase_ < 0x80000000u ? kFull : -kFull;
      break;
    case Wave::Triangle: {
      const auto t = static_cast<std::int32_t>(phase_ >> 16);  // 0..65535
      wave = t < 32768 ? 2 * t - kFull : 2 * (65535 - t) - kFull;
      break;
    }
    case Wave::Noise: {
      // A 16-bit Galois LFSR, seeded per note: the same noise every time.
      const bool bit = (noise_ & 1u) != 0;
      noise_ = static_cast<std::uint16_t>(noise_ >> 1);
      if (bit) {
        noise_ = static_cast<std::uint16_t>(noise_ ^ 0xB400u);
      }
      wave = (noise_ & 1u) != 0 ? kFull : -kFull;
      break;
    }
  }
  phase_ += step_;

  // Linear fades, reaching zero exactly at the note's first and last sample.
  std::int32_t envelope = kUnity;
  if (position_ < attack_) {
    envelope = static_cast<std::int32_t>(static_cast<std::int64_t>(position_) * kUnity / attack_);
  }
  const std::uint32_t remaining = noteLength_ - 1 - position_;
  if (remaining < release_) {
    envelope = std::min(envelope, static_cast<std::int32_t>(static_cast<std::int64_t>(remaining) * kUnity / release_));
  }
  const std::int32_t shaped = wave * envelope / kUnity;
  const std::int32_t sample = clampTo(shaped * gain_ / kUnity, peak_);

  if (++position_ == noteLength_) {
    if (++note_ < recipeFor(cue_).noteCount) {
      beginNote();
    } else {
      playing_ = false;
    }
  }
  return static_cast<std::int16_t>(sample);
}

std::size_t CueVoice::render(std::int16_t* out, std::size_t count) {
  std::size_t sounding = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const bool fading = fadeLeft_ > 0;
    if (!playing_ && !fading) {
      out[i] = 0;
      continue;
    }
    std::int32_t sample = 0;
    if (playing_) {
      sample = next();
      last_ = sample;
    }
    if (fading) {
      sample += static_cast<std::int32_t>(static_cast<std::int64_t>(fadeFrom_) * fadeLeft_ / fadeLength_);
      --fadeLeft_;
    }
    out[i] = static_cast<std::int16_t>(clampTo(sample, kFull));
    ++sounding;
  }
  return sounding;
}

}  // namespace tandem

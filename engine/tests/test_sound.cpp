// CueVoice (tandem/sound.hpp): the engine's cue sounds. Properties every cue
// must have, then golden hashes that pin the exact samples, so the simulator
// and the device are known to play the same thing.

#include <doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "tandem/cue.hpp"
#include "tandem/sound.hpp"

using namespace tandem;

namespace {

Cue cueAt(std::size_t i) { return static_cast<Cue>(i); }

const SoundLevel kLevels[] = {SoundLevel::Quiet, SoundLevel::Normal, SoundLevel::Loud};

// The whole cue, then `tail` samples of what follows.
std::vector<std::int16_t> renderCue(Cue cue, std::uint32_t rate = 48000, SoundLevel level = SoundLevel::Normal,
                                    std::size_t tail = 0, std::size_t* sounding = nullptr) {
  CueVoice v(rate, level);
  REQUIRE(v.start(cue));
  std::vector<std::int16_t> out(cueLength(cue, rate) + tail);
  const std::size_t n = v.render(out.data(), out.size());
  if (sounding != nullptr) {
    *sounding = n;
  }
  return out;
}

int peak(const std::vector<std::int16_t>& s, std::size_t from = 0, std::size_t to = SIZE_MAX) {
  int p = 0;
  for (std::size_t i = from; i < std::min(to, s.size()); ++i) {
    p = std::max(p, std::abs(static_cast<int>(s[i])));
  }
  return p;
}

// FNV-1a over the samples as little-endian bytes.
std::uint64_t fnv1a(const std::vector<std::int16_t>& s) {
  std::uint64_t h = 1469598103934665603ULL;
  for (const std::int16_t x : s) {
    const auto u = static_cast<std::uint16_t>(x);
    for (const std::uint8_t byte : {static_cast<std::uint8_t>(u & 0xFF), static_cast<std::uint8_t>(u >> 8)}) {
      h ^= byte;
      h *= 1099511628211ULL;
    }
  }
  return h;
}

std::string hex(std::uint64_t h) {
  char text[19];
  std::snprintf(text, sizeof text, "0x%016llx", static_cast<unsigned long long>(h));
  return text;
}

}  // namespace

TEST_CASE("every cue lasts between a few ms and 500 ms, and scales with the rate") {
  for (std::size_t i = 0; i < kCueCount; ++i) {
    INFO(cueName(cueAt(i)));
    const std::size_t at48 = cueLength(cueAt(i), 48000);
    CHECK(at48 >= 48 * 3);
    CHECK(at48 <= 48 * 500);
    const std::size_t at16 = cueLength(cueAt(i), 16000);
    CHECK(at16 * 3 <= at48 + 12);
    CHECK(at16 * 3 + 12 >= at48);
  }
}

TEST_CASE("a cue sounds for exactly its length, then the voice is silent and idle") {
  for (std::size_t i = 0; i < kCueCount; ++i) {
    INFO(cueName(cueAt(i)));
    std::size_t sounding = 0;
    const auto s = renderCue(cueAt(i), 48000, SoundLevel::Normal, 500, &sounding);
    CHECK(sounding == cueLength(cueAt(i), 48000));
    CHECK(peak(s, sounding) == 0);
    CHECK(peak(s, 0, sounding) > 0);
  }
  CueVoice v;
  CHECK_FALSE(v.active());
  std::int16_t out[64];
  std::fill(std::begin(out), std::end(out), std::int16_t{7});
  CHECK(v.render(out, 64) == 0);
  CHECK(std::all_of(std::begin(out), std::end(out), [](std::int16_t x) { return x == 0; }));
  REQUIRE(v.start(Cue::Move));
  CHECK(v.active());
  std::vector<std::int16_t> rest(cueLength(Cue::Move, 48000));
  v.render(rest.data(), rest.size());
  CHECK_FALSE(v.active());
}

TEST_CASE("no sample exceeds the level's peak, and each level is louder than the last") {
  CHECK(peakFor(SoundLevel::Off) == 0);
  CHECK(peakFor(SoundLevel::Quiet) < peakFor(SoundLevel::Normal));
  CHECK(peakFor(SoundLevel::Normal) < peakFor(SoundLevel::Loud));
  CHECK(peakFor(SoundLevel::Loud) <= 16384);  // half of full scale
  for (std::size_t i = 0; i < kCueCount; ++i) {
    int previous = 0;
    for (const SoundLevel level : kLevels) {
      INFO(cueName(cueAt(i)), " level ", static_cast<int>(level));
      const int p = peak(renderCue(cueAt(i), 48000, level));
      CHECK(p <= peakFor(level));
      CHECK(p > peakFor(level) / 8);  // audible, not a whisper
      CHECK(p > previous);
      previous = p;
    }
  }
}

TEST_CASE("every cue fades in and out: no click at either end") {
  for (const std::uint32_t rate : {8000u, 16000u, 48000u}) {
    for (std::size_t i = 0; i < kCueCount; ++i) {
      INFO(cueName(cueAt(i)), " at ", rate);
      const auto s = renderCue(cueAt(i), rate, SoundLevel::Loud);
      const int p = peakFor(SoundLevel::Loud);
      CHECK(s.front() == 0);
      CHECK(s.back() == 0);
      const std::size_t quarterMs = std::max<std::size_t>(1, rate / 4000);
      CHECK(peak(s, 0, quarterMs) < p / 2);
      CHECK(peak(s, s.size() - quarterMs) < p / 2);
    }
  }
}

TEST_CASE("rendering is deterministic, whatever the chunk size and what came before") {
  for (std::size_t i = 0; i < kCueCount; ++i) {
    INFO(cueName(cueAt(i)));
    const Cue cue = cueAt(i);
    const auto whole = renderCue(cue);
    CHECK(renderCue(cue) == whole);
    for (const std::size_t chunk : {std::size_t{1}, std::size_t{7}, std::size_t{256}}) {
      CueVoice v;
      REQUIRE(v.start(cue));
      std::vector<std::int16_t> pieces(whole.size());
      for (std::size_t at = 0; at < pieces.size(); at += chunk) {
        v.render(pieces.data() + at, std::min(chunk, pieces.size() - at));
      }
      CHECK(pieces == whole);
    }
    // A voice that played other cues first plays this one the same.
    CueVoice used;
    for (std::size_t j = 0; j < kCueCount; ++j) {
      used.start(cueAt(j));
      std::vector<std::int16_t> skip(cueLength(cueAt(j), 48000) + 100);
      used.render(skip.data(), skip.size());
    }
    REQUIRE(used.start(cue));
    std::vector<std::int16_t> again(whole.size());
    used.render(again.data(), again.size());
    CHECK(again == whole);
  }
}

TEST_CASE("a cue replaces one that matters no more; a lesser one is dropped") {
  CHECK(cuePriority(Cue::Problem) > cuePriority(Cue::Ending));
  CHECK(cuePriority(Cue::Ending) > cuePriority(Cue::Accepted));
  CHECK(cuePriority(Cue::Accepted) == cuePriority(Cue::Rejected));
  CHECK(cuePriority(Cue::Rejected) > cuePriority(Cue::Select));
  CHECK(cuePriority(Cue::Select) == cuePriority(Cue::Back));
  CHECK(cuePriority(Cue::Back) > cuePriority(Cue::Move));
  CHECK(cuePriority(Cue::Move) > cuePriority(Cue::Keystroke));
  CHECK(cuePriority(Cue::Keystroke) > cuePriority(Cue::Reveal));

  // A lesser cue while Select plays: ignored, and Select plays on unchanged.
  const auto select = renderCue(Cue::Select);
  CueVoice v;
  REQUIRE(v.start(Cue::Select));
  std::vector<std::int16_t> out(select.size());
  v.render(out.data(), 1000);
  CHECK_FALSE(v.start(Cue::Reveal));
  CHECK_FALSE(v.start(Cue::Move));
  v.render(out.data() + 1000, out.size() - 1000);
  CHECK(out == select);

  // An equal or greater one starts over; the old one fades out under it.
  // Cut where Select is loud, so stopping it dead would be a step.
  CueVoice w;
  REQUIRE(w.start(Cue::Select));
  std::int16_t last = 0;
  for (int i = 0; i < 2000 && std::abs(static_cast<int>(last)) < peakFor(SoundLevel::Normal) / 2; ++i) {
    w.render(&last, 1);
  }
  REQUIRE(std::abs(static_cast<int>(last)) >= peakFor(SoundLevel::Normal) / 2);
  const std::vector<std::int16_t> a = {last};
  REQUIRE(w.start(Cue::Back));
  std::vector<std::int16_t> b(cueLength(Cue::Back, 48000) + 200);
  const std::size_t sounding = w.render(b.data(), b.size());
  CHECK(sounding == cueLength(Cue::Back, 48000));
  CHECK(std::abs(b.front() - a.back()) <= peakFor(SoundLevel::Normal) / 8);  // no step
  const auto back = renderCue(Cue::Back);
  // After the fade (a quarter of a millisecond) it is exactly Back.
  CHECK(std::equal(back.begin() + 12, back.end(), b.begin() + 12));
  CHECK(w.start(Cue::Problem));
}

TEST_CASE("Off silences at once with a short fade, and refuses new cues") {
  CueVoice v;
  REQUIRE(v.start(Cue::Ending));
  std::vector<std::int16_t> out(2000);
  v.render(out.data(), out.size());
  const std::int16_t last = out.back();
  v.setLevel(SoundLevel::Off);
  CHECK(v.level() == SoundLevel::Off);
  std::vector<std::int16_t> after(100);
  const std::size_t sounding = v.render(after.data(), after.size());
  CHECK(sounding <= 12);
  CHECK(std::abs(after.front()) <= std::abs(static_cast<int>(last)));
  CHECK(peak(after, sounding) == 0);
  CHECK_FALSE(v.active());
  CHECK_FALSE(v.start(Cue::Problem));
  CHECK(v.render(after.data(), after.size()) == 0);

  // Back on: the next cue plays at the new level.
  v.setLevel(SoundLevel::Quiet);
  REQUIRE(v.start(Cue::Problem));
  std::vector<std::int16_t> quiet(cueLength(Cue::Problem, 48000));
  v.render(quiet.data(), quiet.size());
  CHECK(quiet == renderCue(Cue::Problem, 48000, SoundLevel::Quiet));
}

TEST_CASE("stop() fades the cue out within a quarter of a millisecond") {
  CueVoice v;
  REQUIRE(v.start(Cue::Accepted));
  std::vector<std::int16_t> out(3000);
  v.render(out.data(), out.size());
  v.stop();
  std::vector<std::int16_t> after(50);
  CHECK(v.render(after.data(), after.size()) <= 12);
  CHECK(peak(after, 12) == 0);
  CHECK_FALSE(v.active());
  v.stop();  // idle: nothing to do
  CHECK_FALSE(v.active());
}

TEST_CASE("tones have their pitch at any rate") {
  // Move is one triangle note of 1568 Hz for 14 ms: about 2 * 1568 * 0.014
  // sign changes, whatever the sample rate.
  for (const std::uint32_t rate : {8000u, 22050u, 48000u, 96000u}) {
    INFO(rate);
    const auto s = renderCue(Cue::Move, rate);
    int changes = 0;
    for (std::size_t i = 1; i < s.size(); ++i) {
      changes += (s[i - 1] < 0) != (s[i] < 0) && s[i - 1] != 0 && s[i] != 0 ? 1 : 0;
    }
    CHECK(changes >= 41);
    CHECK(changes <= 45);
  }
}

TEST_CASE("the ticks are noise: about half the samples change sign") {
  for (const Cue cue : {Cue::Reveal, Cue::Keystroke}) {
    INFO(cueName(cue));
    const auto s = renderCue(cue);
    int changes = 0;
    for (std::size_t i = 1; i < s.size(); ++i) {
      changes += (s[i - 1] < 0) != (s[i] < 0) ? 1 : 0;
    }
    CHECK(changes > static_cast<int>(s.size()) / 4);
    CHECK(changes < static_cast<int>(s.size()) * 3 / 4);
  }
}

TEST_CASE("sample rates are clamped to 8 to 96 kHz") {
  CHECK(CueVoice(0).sampleRate() == CueVoice::kMinSampleRate);
  CHECK(CueVoice(7999).sampleRate() == CueVoice::kMinSampleRate);
  CHECK(CueVoice(22050).sampleRate() == 22050);
  CHECK(CueVoice(1000000).sampleRate() == CueVoice::kMaxSampleRate);
  CHECK(cueLength(Cue::Move, 0) == cueLength(Cue::Move, CueVoice::kMinSampleRate));
}

// The exact samples, at 48 kHz and the Normal level. A deliberate change to
// a sound changes its hash: audition it (tandem-cues), then update the
// value here. The same numbers on every compiler and target are what makes
// the simulator sound like the device.
TEST_CASE("golden hashes pin every cue's samples") {
  const char* const expected[kCueCount] = {
      "0x1c6766566898c63b",  // reveal
      "0xd2b9b540f2866355",  // keystroke
      "0x63113ce59a6a37d9",  // move
      "0x23552989c453ea3d",  // select
      "0x0711068cd241d7ea",  // back
      "0x588f3278da0eccdf",  // accepted
      "0x25175b6b9ef3a1db",  // rejected
      "0x79b7b06f782b7671",  // ending
      "0xed5dd636f82124f0",  // problem
  };
  for (std::size_t i = 0; i < kCueCount; ++i) {
    INFO(cueName(cueAt(i)));
    CHECK(hex(fnv1a(renderCue(cueAt(i)))) == expected[i]);
  }
}

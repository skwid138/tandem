#include "sound_output.hpp"

#include <algorithm>

namespace tandem::desktop {

std::size_t framesToQueue(std::size_t queuedFrames, std::size_t targetFrames, bool anyActive) {
  if (!anyActive || queuedFrames >= targetFrames) {
    return 0;
  }
  return targetFrames - queuedFrames;
}

void interleave(const std::int16_t* left, const std::int16_t* right, std::size_t frames, std::int16_t* out) {
  const std::int16_t* r = right != nullptr ? right : left;
  for (std::size_t i = 0; i < frames; ++i) {
    out[2 * i] = left[i];
    out[2 * i + 1] = r[i];
  }
}

std::unique_ptr<SoundOutput> SoundOutput::open(std::size_t views, std::string& error) {
  if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
    error = std::string("SDL audio could not start: ") + SDL_GetError();
    return nullptr;
  }
  SDL_AudioSpec want;
  SDL_zero(want);
  want.freq = static_cast<int>(kSoundSampleRate);
  want.format = AUDIO_S16SYS;
  want.channels = 2;
  want.samples = 512;
  SDL_AudioSpec have;
  // No allowed changes: SDL converts to whatever the device needs.
  const SDL_AudioDeviceID device = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
  if (device == 0) {
    error = std::string("cannot open an audio device: ") + SDL_GetError();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return nullptr;
  }
  SDL_PauseAudioDevice(device, 0);
  return std::unique_ptr<SoundOutput>(new SoundOutput(device, views));
}

SoundOutput::SoundOutput(SDL_AudioDeviceID device, std::size_t views)
    : device_(device), voices_(std::max<std::size_t>(1, views), CueVoice(kSoundSampleRate)) {}

SoundOutput::~SoundOutput() {
  SDL_CloseAudioDevice(device_);
  SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void SoundOutput::cue(std::size_t view, Cue cue) {
  if (view < voices_.size()) {
    voices_[view].start(cue);
  }
}

bool SoundOutput::voiceActive(std::size_t view) const { return view < voices_.size() && voices_[view].active(); }

void SoundOutput::update() {
  constexpr std::size_t kBytesPerFrame = 2 * sizeof(std::int16_t);
  const bool anyActive = std::any_of(voices_.begin(), voices_.end(), [](const CueVoice& v) { return v.active(); });
  std::size_t frames = framesToQueue(queuedBytes() / kBytesPerFrame, kSoundQueueFrames, anyActive);
  constexpr std::size_t kChunk = 256;
  std::int16_t left[kChunk];
  std::int16_t right[kChunk];
  std::int16_t stereo[2 * kChunk];
  while (frames > 0) {
    const std::size_t n = std::min(frames, kChunk);
    voices_[0].render(left, n);
    const bool twoViews = voices_.size() > 1;
    if (twoViews) {
      voices_[1].render(right, n);
    }
    interleave(left, twoViews ? right : nullptr, n, stereo);
    SDL_QueueAudio(device_, stereo, static_cast<Uint32>(n * kBytesPerFrame));
    frames -= n;
  }
}

std::uint32_t SoundOutput::queuedBytes() const { return SDL_GetQueuedAudioSize(device_); }

}  // namespace tandem::desktop

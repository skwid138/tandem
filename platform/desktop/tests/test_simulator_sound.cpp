// The simulator's sound under SDL's dummy audio driver: no sound is heard,
// but the device opens, takes queued samples and plays them in real time.
// ctest sets SDL_AUDIODRIVER=dummy and SDL_VIDEODRIVER=dummy.

#include <doctest.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>

#include "simulator.hpp"
#include "sound_output.hpp"

namespace fs = std::filesystem;
using tandem::Cue;
using tandem::desktop::SimOptions;
using tandem::desktop::Simulator;
using tandem::desktop::SoundOutput;

namespace {

struct TempDir {
  fs::path path;
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("tandem-sim-sound-test-" + std::to_string(stamp));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

SimOptions optionsIn(const TempDir& dir) {
  SDL_setenv("SDL_VIDEODRIVER", "dummy", 0);
  SDL_setenv("SDL_AUDIODRIVER", "dummy", 0);
  SimOptions o;
  o.contentRoot = (fs::path(TANDEM_SOURCE_DIR) / "content").string();
  o.savesDir = (dir.path / "saves").string();
  o.screenshotsDir = (dir.path / "out").string();
  o.scale = 1;
  o.roles = {"archivist", "gardener"};
  return o;
}

std::unique_ptr<Simulator> start(const SimOptions& options) {
  auto created = Simulator::create(options, 0);
  INFO("Simulator::create failed: ", created.error);
  REQUIRE(created.simulator != nullptr);
  return std::move(created.simulator);
}

SDL_Event keyDown(SDL_Keycode key) {
  SDL_Event e;
  std::memset(&e, 0, sizeof e);
  e.type = SDL_KEYDOWN;
  e.key.keysym.sym = key;
  return e;
}

struct CerrCapture {
  std::ostringstream text;
  std::streambuf* old;
  CerrCapture() : old(std::cerr.rdbuf(text.rdbuf())) {}
  ~CerrCapture() { std::cerr.rdbuf(old); }
};

// Lets the typewriter start, then presses Enter twice: the first finishes the
// reveal, the second opens the actions, a Select cue in the active view.
void makeACue(Simulator& sim) {
  SDL_Delay(5);
  sim.frame(0);
  sim.handleEvent(keyDown(SDLK_RETURN));  // completes the reveal
  sim.handleEvent(keyDown(SDLK_RETURN));  // the actions: Select
  sim.frame(0);
}

}  // namespace

TEST_CASE("without --sound the simulator is silent until F10") {
  TempDir dir;
  CerrCapture log;
  auto sim = start(optionsIn(dir));
  CHECK_FALSE(sim->soundOn());
  makeACue(*sim);
  CHECK(sim->queuedAudioBytes() == 0);

  sim->handleEvent(keyDown(SDLK_F10));
  CHECK(sim->soundOn());
  CHECK(log.text.str().find("sound on") != std::string::npos);
  sim->handleEvent(keyDown(SDLK_ESCAPE));  // back to the scene: Back
  sim->frame(0);
  CHECK(sim->voiceActive(0));
  // The cue reaches SDL's queue. The device drains it in real time, so look
  // after each frame while the voice plays: a stall would have to empty the
  // queue after every one of them to miss it.
  bool queued = sim->queuedAudioBytes() > 0;
  for (int i = 0; i < 10 && !queued; ++i) {
    sim->frame(0);
    queued = sim->queuedAudioBytes() > 0;
  }
  CHECK(queued);

  sim->handleEvent(keyDown(SDLK_F10));
  CHECK_FALSE(sim->soundOn());
  CHECK(sim->queuedAudioBytes() == 0);
  CHECK(log.text.str().find("sound off") != std::string::npos);
}

TEST_CASE("with --sound, cues from either view are queued for playing") {
  TempDir dir;
  CerrCapture log;
  auto options = optionsIn(dir);
  options.sound = true;
  auto sim = start(options);
  REQUIRE(sim->soundOn());
  CHECK(sim->queuedAudioBytes() == 0);  // nothing to play yet
  // Both views open on a scene the typewriter is still revealing, and the
  // simulator ticks every view, so a reveal queues a Reveal cue as often as
  // every 50 ms of reveal time, even in the view that isn't active. Finish
  // the right view's reveal first (any key finishes a reveal and does
  // nothing else), so that once the left view's cue is over both views are
  // quiet.
  sim->handleEvent(keyDown(SDLK_F2));
  sim->handleEvent(keyDown(SDLK_RETURN));
  sim->handleEvent(keyDown(SDLK_F1));
  makeACue(*sim);
  // The left view's cue plays in the left view's voice only. A voice moves
  // on only as frames render it, at most 50 ms a frame, and Select lasts
  // 80 ms: so this holds however long the machine stalls, unlike the bytes
  // left in SDL's queue, which the device drains in real time.
  CHECK(sim->voiceActive(0));
  CHECK_FALSE(sim->voiceActive(1));
  // The dummy device plays in real time: once the cue is over, the queue
  // runs dry. The wait is bounded by elapsed time, not by a count of polls,
  // so a loaded machine's longer delays can't cut it short. No cue is longer
  // than 500 ms and at most 50 ms is queued ahead, so 5 s is ample; a queue
  // that never drains fails here after 5 s. An empty queue alone doesn't
  // mean the cue is over: only 50 ms of it is queued at a time, so a stalled
  // loop can let the device catch up while the voice still plays. So the
  // wait lasts at least as long as the longest cue and its queue.
  const auto start = std::chrono::steady_clock::now();
  const auto cueOver = start + std::chrono::milliseconds(550);
  const auto deadline = start + std::chrono::seconds(5);
  while ((sim->queuedAudioBytes() > 0 || sim->voiceActive(0) || sim->voiceActive(1) ||
          std::chrono::steady_clock::now() < cueOver) &&
         std::chrono::steady_clock::now() < deadline) {
    SDL_Delay(10);
    sim->frame(0);
  }
  REQUIRE(sim->queuedAudioBytes() == 0);
  // The cue was rendered to its end: the queue is empty because it played.
  REQUIRE_FALSE(sim->voiceActive(0));
  REQUIRE_FALSE(sim->voiceActive(1));
  // And nothing more is queued while both views are quiet: watched for at
  // least 200 ms, four times the 50 ms between a reveal's cues.
  for (int i = 0; i < 20; ++i) {
    SDL_Delay(10);
    sim->frame(0);
    INFO("poll ", i, " after the queue ran dry");
    REQUIRE(sim->queuedAudioBytes() == 0);
  }
  // The right view's cue: its reveal is finished, so Enter opens the
  // actions, a Select. The left view is active again before the frame that
  // plays it, so the cue of a view that isn't active must be played too.
  sim->handleEvent(keyDown(SDLK_F2));
  sim->handleEvent(keyDown(SDLK_RETURN));
  sim->handleEvent(keyDown(SDLK_F1));
  sim->frame(0);
  CHECK(sim->voiceActive(1));
  CHECK_FALSE(sim->voiceActive(0));
}

TEST_CASE("each view's cues play in its own voice, and only there") {
  SDL_setenv("SDL_AUDIODRIVER", "dummy", 0);
  std::string error;
  auto sound = SoundOutput::open(2, error);
  INFO("SoundOutput::open failed: ", error);
  REQUIRE(sound != nullptr);
  CHECK_FALSE(sound->voiceActive(0));
  CHECK_FALSE(sound->voiceActive(1));
  CHECK_FALSE(sound->voiceActive(2));  // no such view: no voice
  sound->cue(1, Cue::Select);
  CHECK(sound->voiceActive(1));
  CHECK_FALSE(sound->voiceActive(0));
  sound->cue(0, Cue::Back);
  CHECK(sound->voiceActive(0));
  sound->cue(2, Cue::Select);  // ignored, as before
  CHECK_FALSE(sound->voiceActive(2));
  // Rendering, not time, ends a cue: one update renders at most the 50 ms
  // queue, less than either 80 ms cue.
  sound->update();
  CHECK(sound->voiceActive(0));
  CHECK(sound->voiceActive(1));
  // Both voices play to their end: each is rendered, not only started.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while ((sound->voiceActive(0) || sound->voiceActive(1)) && std::chrono::steady_clock::now() < deadline) {
    SDL_Delay(10);
    sound->update();
  }
  CHECK_FALSE(sound->voiceActive(0));
  CHECK_FALSE(sound->voiceActive(1));
}

TEST_CASE("when audio can't open, the simulator runs silently and says why") {
  TempDir dir;
  CerrCapture log;
  auto options = optionsIn(dir);
  options.sound = true;
  SDL_setenv("SDL_AUDIODRIVER", "no-such-driver", 1);
  auto sim = start(options);
  CHECK_FALSE(sim->soundOn());
  CHECK(log.text.str().find("sound unavailable") != std::string::npos);
  makeACue(*sim);
  CHECK(sim->queuedAudioBytes() == 0);
  sim->handleEvent(keyDown(SDLK_F10));  // tries again, and still can't
  CHECK_FALSE(sim->soundOn());
  sim.reset();
  SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
}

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

namespace fs = std::filesystem;
using tandem::desktop::SimOptions;
using tandem::desktop::Simulator;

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

// Lets the typewriter finish, then presses Enter for the actions: a Select
// cue in the active view.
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
  CHECK(sim->queuedAudioBytes() > 0);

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
  makeACue(*sim);
  CHECK(sim->queuedAudioBytes() > 0);
  // The dummy device plays in real time: once the cue is over, the queue
  // runs dry and nothing more is queued while both views are quiet.
  for (int i = 0; i < 100 && sim->queuedAudioBytes() > 0; ++i) {
    SDL_Delay(10);
    sim->frame(0);
  }
  REQUIRE(sim->queuedAudioBytes() == 0);
  sim->frame(0);
  CHECK(sim->queuedAudioBytes() == 0);
  // The right view's cue.
  sim->handleEvent(keyDown(SDLK_F2));
  makeACue(*sim);
  CHECK(sim->queuedAudioBytes() > 0);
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

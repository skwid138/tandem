// The SDL simulator under SDL's dummy video driver: no window appears, but
// events, rendering, presenting and screenshots run for real.

#include <doctest.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "simulator.hpp"

namespace fs = std::filesystem;
using tandem::desktop::SimOptions;
using tandem::desktop::Simulator;

namespace {

struct TempDir {
  fs::path path;
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("tandem-sim-test-" + std::to_string(stamp));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

SimOptions optionsIn(const TempDir& dir) {
  // ctest sets SDL_VIDEODRIVER=dummy; this keeps a direct run headless too
  // without overriding a driver someone chose.
  SDL_setenv("SDL_VIDEODRIVER", "dummy", 0);
  SimOptions o;
  o.contentRoot = (fs::path(TANDEM_SOURCE_DIR) / "content").string();
  o.savesDir = (dir.path / "saves").string();
  o.screenshotsDir = (dir.path / "out").string();
  o.scale = 1;
  return o;
}

// Tests present without the 33 ms cap, so each frame() is deterministic;
// the pacing test passes its own interval.
std::unique_ptr<Simulator> start(const SimOptions& options, std::uint32_t presentIntervalMs = 0) {
  auto created = Simulator::create(options, presentIntervalMs);
  INFO("Simulator::create failed: ", created.error);
  REQUIRE(created.simulator != nullptr);
  return std::move(created.simulator);
}

SDL_Event keyDown(SDL_Keycode key, Uint16 mod = KMOD_NONE, bool repeat = false) {
  SDL_Event e;
  std::memset(&e, 0, sizeof e);
  e.type = SDL_KEYDOWN;
  e.key.keysym.sym = key;
  e.key.keysym.mod = mod;
  e.key.repeat = repeat ? 1 : 0;
  return e;
}

SDL_Event click(int x, int y) {
  SDL_Event e;
  std::memset(&e, 0, sizeof e);
  e.type = SDL_MOUSEBUTTONDOWN;
  e.button.button = SDL_BUTTON_LEFT;
  e.button.x = x;
  e.button.y = y;
  return e;
}

SDL_Event ofType(Uint32 type) {
  SDL_Event e;
  std::memset(&e, 0, sizeof e);
  e.type = type;
  return e;
}

// Captures std::cerr, where the simulator logs, for the scope's lifetime.
struct CerrCapture {
  std::ostringstream text;
  std::streambuf* old;
  CerrCapture() : old(std::cerr.rdbuf(text.rdbuf())) {}
  ~CerrCapture() { std::cerr.rdbuf(old); }
};

bool isPng240x135(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  const std::string png((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return png.size() > 24 && png.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0 &&
         png.compare(16, 8, std::string("\0\0\0\xF0\0\0\0\x87", 8)) == 0;
}

}  // namespace

TEST_CASE("two views start with the left one active; F1, F2 and clicks switch") {
  TempDir dir;
  auto sim = start(optionsIn(dir));
  CHECK(sim->viewCount() == 2);
  CHECK(sim->activeView() == 0);
  sim->handleEvent(keyDown(SDLK_F2));
  CHECK(sim->activeView() == 1);
  sim->handleEvent(keyDown(SDLK_F1));
  CHECK(sim->activeView() == 0);

  const auto layout = tandem::desktop::computeLayout(2, 1);
  const auto& right = layout.views[1];
  sim->handleEvent(click(right.x + 5, right.y + 5));
  CHECK(sim->activeView() == 1);
  sim->handleEvent(click(2, 2));
  CHECK(sim->activeView() == 0);
}

TEST_CASE("each view shows its exact frame at the integer scale, inside the active highlight") {
  TempDir dir;
  auto options = optionsIn(dir);
  options.roles = {"archivist", "gardener"};
  options.scale = 2;
  auto sim = start(options);
  sim->frame(0);

  int width = 0;
  int height = 0;
  auto pixels = sim->readComposite(width, height);
  const auto layout = tandem::desktop::computeLayout(2, 2);
  REQUIRE(width == layout.windowWidth);
  REQUIRE(height == layout.windowHeight);
  REQUIRE(pixels.size() == static_cast<std::size_t>(width * height));
  auto at = [&](int x, int y) { return pixels[static_cast<std::size_t>(y * width + x)]; };
  // ARGB8888 back to RGB565 by truncation: exact for widened RGB565 values.
  auto to565 = [](std::uint32_t argb) {
    return static_cast<tandem::Rgb565>((((argb >> 16) & 0xF8u) << 8) | (((argb >> 8) & 0xFCu) << 3) |
                                       ((argb & 0xFFu) >> 3));
  };

  for (std::size_t v = 0; v < 2; ++v) {
    const auto& rect = layout.views[v];
    const auto& frame = sim->viewFrame(v);
    int mismatches = 0;
    for (int y = 0; y < rect.h; ++y) {
      for (int x = 0; x < rect.w; ++x) {
        if (to565(at(rect.x + x, rect.y + y)) != frame.pixel(x / 2, y / 2)) {
          ++mismatches;
        }
      }
    }
    CHECK_MESSAGE(mismatches == 0, "view ", v, " differs from its frame");
  }

  // The highlight ring: the active (left) view's differs from the other's,
  // and they swap when the right view becomes active.
  const auto ringPixel = [&](std::size_t v) {
    const auto& rect = layout.views[v];
    return at(rect.x - 1, rect.y + rect.h / 2);
  };
  const auto activeColour = ringPixel(0);
  const auto inactiveColour = ringPixel(1);
  CHECK(activeColour != inactiveColour);
  sim->handleEvent(keyDown(SDLK_F2));
  pixels = sim->readComposite(width, height);
  CHECK(ringPixel(1) == activeColour);
  CHECK(ringPixel(0) == inactiveColour);
}

TEST_CASE("a single --role view has nothing to switch to") {
  TempDir dir;
  auto options = optionsIn(dir);
  options.roles = {"archivist"};
  auto sim = start(options);
  CHECK(sim->viewCount() == 1);
  sim->handleEvent(keyDown(SDLK_F2));
  CHECK(sim->activeView() == 0);
}

TEST_CASE("F12 writes one native 240x135 PNG per view") {
  TempDir dir;
  auto options = optionsIn(dir);
  options.roles = {"archivist", "gardener"};
  auto sim = start(options);
  sim->frame(0);
  sim->handleEvent(keyDown(SDLK_F12));
  sim->handleEvent(keyDown(SDLK_F12, KMOD_NONE, true));  // auto-repeat: no second set

  std::vector<fs::path> files;
  for (const auto& entry : fs::directory_iterator(dir.path / "out")) {
    files.push_back(entry.path());
  }
  std::sort(files.begin(), files.end());
  REQUIRE(files.size() == 2);
  CHECK(files[0].filename().string().find("-01-p1-archivist.png") != std::string::npos);
  CHECK(files[1].filename().string().find("-01-p2-gardener.png") != std::string::npos);
  for (const auto& f : files) {
    CHECK(isPng240x135(f));
  }

  const auto again = sim->saveScreenshots();
  REQUIRE(again.size() == 2);
  CHECK(again[0].filename().string().find("-02-p1-") != std::string::npos);
}

TEST_CASE("Ctrl+Q or closing the window quits; plain q and repeats don't") {
  TempDir dir;
  auto sim = start(optionsIn(dir));
  sim->handleEvent(keyDown(SDLK_q));
  sim->handleEvent(keyDown(SDLK_q, KMOD_LCTRL, true));
  CHECK_FALSE(sim->quitRequested());
  sim->handleEvent(keyDown(SDLK_q, KMOD_LCTRL));
  CHECK(sim->quitRequested());

  sim.reset();
  auto other = start(optionsIn(dir));
  other->handleEvent(ofType(SDL_QUIT));
  CHECK(other->quitRequested());
}

TEST_CASE("a frame is presented only when a game or the chrome changed") {
  TempDir dir;
  auto options = optionsIn(dir);
  // Missing content: each game sits on its error screen, which never animates.
  options.contentRoot = (dir.path / "no-content").string();
  auto sim = start(options);
  sim->frame(0);
  const auto first = sim->presentCount();
  CHECK(first == 1);
  sim->frame(0);
  sim->frame(0);
  CHECK(sim->presentCount() == first);

  sim->handleEvent(keyDown(SDLK_F2));  // the highlight moves
  sim->frame(0);
  CHECK(sim->presentCount() == first + 1);
  sim->handleEvent(keyDown(SDLK_F2));  // already active: nothing changes
  sim->frame(0);
  CHECK(sim->presentCount() == first + 1);

  SDL_Event exposed = ofType(SDL_WINDOWEVENT);
  exposed.window.event = SDL_WINDOWEVENT_EXPOSED;
  sim->handleEvent(exposed);
  sim->frame(0);
  CHECK(sim->presentCount() == first + 2);
}

TEST_CASE("presents are capped by the interval, and the last change still goes out") {
  TempDir dir;
  auto options = optionsIn(dir);
  options.contentRoot = (dir.path / "no-content").string();  // a static error screen
  constexpr std::uint32_t kInterval = 200;
  auto sim = start(options, kInterval);
  // Taken before the first frame: the pacer starts its interval inside
  // frame(), so a time taken after it returns can be later than the pacer's
  // and make a correct present look early on a slow runner.
  const auto firstPresent = std::chrono::steady_clock::now();
  sim->frame(0);
  REQUIRE(sim->presentCount() == 1);

  sim->handleEvent(keyDown(SDLK_F2));  // a change right after a present
  sim->frame(0);
  sim->frame(0);
  CHECK(sim->presentCount() == 1);  // held back, still pending

  // No further changes: the pending one is presented once the interval is up.
  while (sim->presentCount() == 1 &&
         std::chrono::steady_clock::now() - firstPresent < std::chrono::milliseconds(2000)) {
    sim->frame(20);
  }
  CHECK(sim->presentCount() == 2);
  CHECK(std::chrono::steady_clock::now() - firstPresent >= std::chrono::milliseconds(kInterval));
}

TEST_CASE("F6 logs whether the reset could be saved") {
  TempDir dir;
  {
    auto options = optionsIn(dir);
    options.roles = {"archivist", "gardener"};
    auto sim = start(options);
    sim->frame(0);
    CerrCapture log;
    sim->handleEvent(keyDown(SDLK_F6));
    CHECK(log.text.str().find("p1: progress reset") != std::string::npos);
  }
  {
    // On the role selection screen no role is loaded, so nothing is reset.
    auto sim = start(optionsIn(dir));
    sim->frame(0);
    CerrCapture log;
    sim->handleEvent(keyDown(SDLK_F6));
    CHECK(log.text.str().find("p1: reset failed: old progress may return") != std::string::npos);
  }
}

TEST_CASE("log lines and the window title never carry raw control characters") {
  TempDir dir;
  auto options = optionsIn(dir);
  options.roles = {"bad\x1b[2Jrole"};
  CerrCapture log;
  auto sim = start(options);
  sim->frame(0);
  CHECK(log.text.str().find('\x1b') == std::string::npos);
  CHECK(log.text.str().find("bad\\x1b[2Jrole") != std::string::npos);
}

TEST_CASE("run() stops after --frames frames") {
  TempDir dir;
  auto options = optionsIn(dir);
  options.frames = 3;
  auto sim = start(options);
  CHECK(sim->run() == 0);
  CHECK(sim->presentCount() >= 1);
  CHECK_FALSE(sim->quitRequested());
}

TEST_CASE("reload and reset reach the games and keep the views as they were") {
  TempDir dir;
  auto sim = start(optionsIn(dir));
  sim->frame(0);
  sim->handleEvent(keyDown(SDLK_F5));
  sim->handleEvent(keyDown(SDLK_F5, KMOD_LSHIFT));
  sim->handleEvent(keyDown(SDLK_F6));
  SDL_Event text = ofType(SDL_TEXTINPUT);
  std::strcpy(text.text.text, "1");
  sim->handleEvent(text);
  sim->handleEvent(keyDown(SDLK_RETURN));
  sim->frame(0);
  CHECK(sim->activeView() == 0);
  CHECK(sim->viewCount() == 2);
  CHECK_FALSE(sim->quitRequested());
}

TEST_CASE("Enter on a view's error screen tries again, and F5 still reloads") {
  TempDir dir;
  // A copy of the example adventure, to break and fix on disk.
  const fs::path content = dir.path / "content";
  const fs::path source = fs::path(TANDEM_SOURCE_DIR) / "content" / "example";
  fs::create_directories(content / "example");
  for (const char* f : {"adventure.toml", "archivist.toml", "gardener.toml"}) {
    fs::copy_file(source / f, content / "example" / f);
  }
  const fs::path adventureFile = content / "example" / "adventure.toml";
  std::ifstream in(adventureFile, std::ios::binary);
  const std::string good((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  auto writeAdventure = [&](const std::string& text) { std::ofstream(adventureFile, std::ios::binary) << text; };

  // The title bar's colour tells the error screen from a playing one,
  // whatever the typewriter has revealed.
  auto titleBarWith = [&](const std::string& text) {
    writeAdventure(text);
    tandem::host::HostStorage c(content);
    tandem::host::HostStorage s(dir.path / "reference-saves");
    tandem::Game g(c, s, tandem::Game::Options{"example", "archivist"});
    tandem::Framebuffer f;
    g.render(f);
    return f.pixel(0, 0);
  };
  const tandem::Rgb565 playing = titleBarWith(good);
  const tandem::Rgb565 error = titleBarWith("format = 2\n");
  REQUIRE(playing != error);

  auto options = optionsIn(dir);
  options.contentRoot = content.string();
  options.roles = {"archivist"};
  auto sim = start(options);
  sim->frame(0);
  CHECK(sim->viewFrame(0).pixel(0, 0) == error);
  sim->handleEvent(keyDown(SDLK_RETURN));  // still broken
  sim->frame(0);
  CHECK(sim->viewFrame(0).pixel(0, 0) == error);
  writeAdventure(good);
  sim->handleEvent(keyDown(SDLK_RETURN));
  sim->frame(0);
  CHECK(sim->viewFrame(0).pixel(0, 0) == playing);

  writeAdventure("format = 2\n");
  sim->handleEvent(keyDown(SDLK_F5));
  sim->frame(0);
  CHECK(sim->viewFrame(0).pixel(0, 0) == error);
  writeAdventure(good);
  sim->handleEvent(keyDown(SDLK_F5));
  sim->frame(0);
  CHECK(sim->viewFrame(0).pixel(0, 0) == playing);
}

TEST_CASE("--library: each view starts on the library, and its keys choose an adventure and a role") {
  TempDir dir;
  auto options = optionsIn(dir);
  options.library = true;
  auto sim = start(options);
  sim->frame(0);
  // The library has no animation, so the view must match a game's frame
  // exactly.
  tandem::host::HostStorage content(options.contentRoot);
  tandem::host::HostStorage saves(dir.path / "reference-saves");
  tandem::Game reference(content, saves, tandem::Game::Options{"", "", true});
  tandem::Framebuffer expected;
  reference.render(expected);
  REQUIRE(reference.snapshot().screen == "library");
  CHECK(std::equal(expected.data(), expected.data() + tandem::kScreenWidth * tandem::kScreenHeight,
                   sim->viewFrame(0).data()));
  SDL_Event text = ofType(SDL_TEXTINPUT);
  std::strcpy(text.text.text, "1");
  sim->handleEvent(text);
  sim->frame(0);
  reference.handleKey(tandem::characterKey('1'));
  reference.render(expected);
  REQUIRE(reference.snapshot().screen == "title");
  CHECK(std::equal(expected.data(), expected.data() + tandem::kScreenWidth * tandem::kScreenHeight,
                   sim->viewFrame(0).data()));
}

TEST_CASE("--compiled plays each role from its package compiled fresh, and logs a compile error once") {
  TempDir dir;
  const fs::path content = dir.path / "content";
  const fs::path source = fs::path(TANDEM_SOURCE_DIR) / "content" / "example";
  fs::create_directories(content / "example");
  for (const char* f : {"adventure.toml", "archivist.toml", "gardener.toml"}) {
    fs::copy_file(source / f, content / "example" / f);
  }
  const fs::path roleFile = content / "example" / "archivist.toml";
  std::ifstream in(roleFile, std::ios::binary);
  const std::string good((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

  auto options = optionsIn(dir);
  options.contentRoot = content.string();
  options.roles = {"archivist"};
  options.compiled = true;
  CerrCapture log;
  auto sim = start(options);
  sim->frame(0);
  CHECK(log.text.str().find("p1: archivist, roles from compiled packages") != std::string::npos);
  const tandem::Rgb565 playing = sim->viewFrame(0).pixel(0, 0);

  std::ofstream(roleFile, std::ios::binary) << "[scenes";
  sim->handleEvent(keyDown(SDLK_F5));
  sim->frame(0);
  sim->frame(0);
  CHECK(sim->viewFrame(0).pixel(0, 0) != playing);
  const std::string logged = log.text.str();
  const std::string line = "p1: the compiler: example/archivist.toml, line 1: not valid TOML";
  CHECK(logged.find(line) != std::string::npos);
  CHECK(logged.find(line) == logged.rfind(line));  // once, not every frame

  std::ofstream(roleFile, std::ios::binary) << good;
  sim->handleEvent(keyDown(SDLK_RETURN));
  sim->frame(0);
  CHECK(sim->viewFrame(0).pixel(0, 0) == playing);
}

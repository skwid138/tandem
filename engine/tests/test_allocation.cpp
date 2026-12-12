// The engine allocates at load time and on saves, never per frame or per
// key (CLAUDE.md, architecture "Constraints"). This file replaces the global
// operator new of the test binary with a counting one; the other tests are
// unaffected.

#include <doctest.h>

#include <atomic>
#include <cstdlib>
#include <new>

#include "support.hpp"
#include "tandem/framebuffer.hpp"
#include "tandem/game.hpp"
#include "tandem/sound.hpp"

namespace {
std::atomic<long> gAllocations{0};
}  // namespace

void* operator new(std::size_t size) {
  ++gAllocations;
  if (void* p = std::malloc(size == 0 ? 1 : size)) {
    return p;
  }
  throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return operator new(size); }
// The nothrow forms must be replaced too: the standard library takes some
// buffers from them (libstdc++'s and libc++'s stable_sort, for one). Left
// alone, they would come from the default allocator but be freed below with
// free(), which ASan reports as a mismatch, and they would go uncounted.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
  ++gAllocations;
  return std::malloc(size == 0 ? 1 : size);
}
void* operator new[](std::size_t size, const std::nothrow_t& tag) noexcept { return operator new(size, tag); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace tandem;
using namespace tandem::test;

namespace {
long allocationsDuring(void (*fn)(Game&, Framebuffer&), Game& g, Framebuffer& f) {
  const long before = gAllocations.load();
  fn(g, f);
  return gAllocations.load() - before;
}
}  // namespace

TEST_CASE("frames, ticks, navigation, typing and looking allocate nothing") {
  MemoryStorage content = exampleContent();
  MemoryStorage saves;
  Framebuffer frame;
  Game g(content, saves, Game::Options{"example", "archivist"});

  // The typewriter running, frame by frame.
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              for (int i = 0; i < 200; ++i) {
                game.tick(16);
                if (game.needsRender()) {
                  game.render(f);
                }
              }
            },
            g, frame) == 0);

  // Moving around the screens without changing the state.
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              press(game, Key::Down);
              press(game, Key::Up);
              game.handleKey(characterKey('.'));
              press(game, Key::Enter);  // the actions menu
              press(game, Key::Down);
              press(game, Key::Up);
              game.handleKey(characterKey('i'));  // inventory
              press(game, Key::Escape);
              press(game, Key::Escape);  // back to the scene
              game.render(f);
            },
            g, frame) == 0);

  // Typing at a prompt and a wrong answer.
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              press(game, Key::Enter);
              game.handleKey(characterKey('1'));  // "Try the cabinet dials"
              for (char c : {'1', '2', '3'}) {
                game.handleKey(characterKey(c));
                game.render(f);
              }
              press(game, Key::Backspace);
              game.handleKey(characterKey('9'));
              press(game, Key::Enter);  // wrong: a message
              game.tick(100000);
              game.render(f);
              press(game, Key::Enter);   // back to the prompt
              press(game, Key::Escape);  // back to the menu
            },
            g, frame) == 0);
}

TEST_CASE("a look action allocates nothing; a state change does (its save record)") {
  const std::string role = replaced(kMiniRole, "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"",
                                    "[[scenes.hall.actions]]\nlabel = \"Look\"\ntext = \"Dust.\"\n\n"
                                    "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"");
  MemoryStorage content = miniContent(kMiniAdventure, role);
  MemoryStorage saves;
  Framebuffer frame;
  Game g(content, saves, Game::Options{"mini", "solo"});
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              press(game, Key::Enter);
              game.handleKey(characterKey('1'));  // Look
              game.render(f);
              press(game, Key::Enter);  // back to the scene
              press(game, Key::Enter);  // and its actions
            },
            g, frame) == 0);
  // The positive control: the counter does see the engine allocate.
  CHECK(allocationsDuring([](Game& game, Framebuffer&) { game.handleKey(characterKey('2')); }, g, frame) > 0);
  CHECK(g.snapshot().items == std::vector<std::string>{"lamp"});
}

TEST_CASE("queueing and draining cues allocates nothing") {
  MemoryStorage content = exampleContent();
  MemoryStorage saves;
  Framebuffer frame;
  Game g(content, saves, Game::Options{"example", "archivist"});
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer&) {
              Cue cues[4];
              for (int i = 0; i < 40; ++i) {
                game.tick(16);  // Reveal cues
                press(game, i % 2 == 0 ? Key::Down : Key::Up);
                while (game.takeCues(cues, 4) > 0) {
                }
              }
              // More than the ring holds, undrained: the overflow is dropped.
              for (int i = 0; i < 40; ++i) {
                press(game, i % 2 == 0 ? Key::Enter : Key::Escape);
              }
              while (game.takeCues(cues, 4) > 0) {
              }
            },
            g, frame) == 0);
}

TEST_CASE("rendering cue sounds allocates nothing") {
  const long before = gAllocations.load();
  {
    CueVoice voice;
    std::int16_t samples[256];
    for (std::size_t i = 0; i < kCueCount; ++i) {
      voice.start(static_cast<Cue>(i));
      for (int chunk = 0; chunk < 100; ++chunk) {
        voice.render(samples, 256);
      }
    }
    voice.setLevel(SoundLevel::Off);
    voice.render(samples, 256);
  }
  CHECK(gAllocations.load() - before == 0);
}

TEST_CASE("the library screen: frames and moving the selection allocate nothing") {
  MemoryStorage content;
  for (int i = 0; i < 12; ++i) {
    const std::string n = std::to_string(10 + i);
    addAdventure(content, "adv" + n, "adv" + n, "Adventure " + n);
  }
  MemoryStorage saves;
  Framebuffer frame;
  Game g(content, saves, Game::Options{"", "", true});
  REQUIRE(g.snapshot().screen == "library");
  CHECK(allocationsDuring(
            [](Game& game, Framebuffer& f) {
              for (int i = 0; i < 11; ++i) {
                press(game, Key::Down);
                game.tick(16);
                game.render(f);
              }
              game.handleKey(characterKey(';'));
              press(game, Key::Escape);  // the top: nothing happens
              game.render(f);
            },
            g, frame) == 0);
}

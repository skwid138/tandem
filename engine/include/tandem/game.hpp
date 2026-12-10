#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "tandem/framebuffer.hpp"
#include "tandem/input.hpp"
#include "tandem/storage.hpp"

namespace tandem {

// The platform-facing facade: everything a backend (simulator, headless
// runner, firmware) needs. One Game is one player's device: one adventure, one
// role, its own state and its own saves. Two Games never share anything;
// players cooperate by talking to each other.
//
// A Game never throws and never aborts on bad content or a bad save. It shows
// an error screen instead, because on the device there is nobody to read a
// log.
class Game {
 public:
  struct Options {
    // Directory of the adventure inside the content storage, e.g. "example".
    std::string adventureDir;
    // Role to play. Empty: show the role selection screen.
    std::string roleId;
  };

  Game(Storage& content, Storage& saves, Options options);
  ~Game();
  Game(const Game&) = delete;
  Game& operator=(const Game&) = delete;

  void handleKey(const KeyEvent& event);

  // Advances animations such as the typewriter reveal.
  void tick(std::uint32_t elapsedMs);

  // Draws the current screen. Always draws a complete frame.
  void render(Framebuffer& frame);

  // True when the screen changed since the last render().
  bool needsRender() const;

  // Development aid: reloads the content files and keeps this role's state
  // where it still fits the new content.
  void reloadContent();

  // Starts this role over and discards its saved progress.
  void resetProgress();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace tandem

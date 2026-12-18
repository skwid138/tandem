#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tandem/cue.hpp"
#include "tandem/framebuffer.hpp"
#include "tandem/input.hpp"
#include "tandem/storage.hpp"

namespace tandem {

// A read-only view of a game for tests, the headless runner and debugging.
struct GameSnapshot {
  // The UI view: "library", "title", "scene", "actions", "prompt",
  // "message", "inventory", "ending", "menu" (Escape from a scene or an
  // ending) or "error".
  std::string screen;
  std::string roleId;   // empty before a role is chosen
  std::string sceneId;  // empty before a role is chosen
  std::vector<std::string> flags;  // sorted
  std::vector<std::string> items;  // sorted
  std::string error;    // set when screen == "error"
  // The adventure being played; empty on the library screen.
  std::string adventureDir;
};

// The platform-facing facade: everything a backend (simulator, headless
// runner, firmware) needs. One Game is one player's device: one adventure
// (or a library of them, one at a time), one role at a time, its own state
// and its own saves. Two Games never share anything; players cooperate by
// talking to each other.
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
    // Offer every adventure directory in the content storage on a library
    // screen (Storage::listDirectories); adventureDir is then unused, and
    // roleId, if set, applies to whichever adventure is chosen. Each
    // adventure keeps its saves under its id, and every directory whose id
    // another one shares is refused, so no two ever share saves. False: the
    // one adventure in adventureDir, as before.
    bool library = false;
    // Read each role from its compiled package ("<stem>.tpk" beside the
    // role's "<stem>.toml", made by the host compiler from that TOML),
    // instead of parsing the TOML: the device then never parses a role.
    // adventure.toml is read as TOML either way. Saves are the same in both:
    // they name scenes, flags and items, never positions in a file. False:
    // the TOML files, as before.
    bool compiledRoles = false;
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

  // The cues (tandem/cue.hpp) made since the last call, oldest first: copies
  // at most `capacity` into `out`, returns how many, and keeps the rest. A
  // platform that plays sound drains them after handleKey() and tick(); one
  // that doesn't may ignore them: at most 16 wait, and later ones are
  // dropped. Never allocates.
  std::size_t takeCues(Cue* out, std::size_t capacity);

  // Reads the content files again and keeps this role's state where it still
  // fits the new content. Each storage is refreshed first (Storage::refresh),
  // so a re-inserted SD card is remounted. Enter on the error screen does
  // the same: one key press, one attempt; nothing retries by itself. A
  // failed attempt stays on the error screen with the problem as it is now,
  // and keeps any progress held in memory for the next attempt. No save is
  // written, cleared or reset by a load, failed or not.
  void reloadContent();

  // Starts this role over and discards its saved progress. Returns false if
  // the fresh state couldn't be saved; the old progress may then come back
  // after a restart. Does nothing, and returns false, when no role is chosen;
  // a role chosen whose content or saves are on the error screen is reset too.
  // The call is the platform's consent, not the player's: it replaces
  // whatever this role's save files hold, a file a newer version may have
  // written included, without the warning the menu's Restart gives
  // (ADR-0004). The desktop simulator's developer key uses it; a key a
  // player can press needs its own confirmation, as the menu has.
  bool resetProgress();

  GameSnapshot snapshot() const;

  // The text the next render() draws, one line per screen row: the title
  // bar, the body rows, then the footer, with trailing spaces removed and
  // rows joined by '\n'. Typewriter progress and scrolling are applied, so
  // it matches the pixels. For tests, the headless runner and debugging.
  std::string screenText() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace tandem

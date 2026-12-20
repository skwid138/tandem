#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <SDL.h>

#include "compiling_storage.hpp"
#include "host_storage.hpp"
#include "key_mapping.hpp"
#include "present_pacer.hpp"
#include "sim_options.hpp"
#include "sound_output.hpp"
#include "tandem/framebuffer.hpp"
#include "tandem/game.hpp"
#include "view_layout.hpp"

namespace tandem::desktop {

// The SDL2 simulator: one window, one independent Game per view. Each game
// has its own content and saves storage, exactly as two devices would; the
// simulator only delivers keys and elapsed time, and presents frames.
class Simulator {
 public:
  struct CreateResult {
    std::unique_ptr<Simulator> simulator;
    int exitCode = 0;   // set when simulator is null: 1 runtime, 3 no video
    std::string error;  // set when simulator is null
  };

  // Starts SDL video and opens the window. SDL is shut down again when the
  // simulator is destroyed, so only one may exist at a time. Presents are at
  // least `presentIntervalMs` apart (see PresentPacer).
  static CreateResult create(const SimOptions& options,
                             std::uint32_t presentIntervalMs = kDefaultPresentIntervalMs);
  ~Simulator();
  Simulator(const Simulator&) = delete;
  Simulator& operator=(const Simulator&) = delete;

  // Runs until quit, or for options.frames frames. Returns the exit code.
  int run();

  // One frame: waits up to waitMs for input, handles it, advances every game
  // by the real elapsed time, and presents only if something changed and the
  // present interval allows it. Pending changes stay pending, so the last
  // state is always presented.
  void frame(int waitMs);

  void handleEvent(const SDL_Event& event);

  // Writes one native 240x135 PNG per view; returns the paths written.
  std::vector<std::filesystem::path> saveScreenshots();

  // Composes the window as frame() would and reads it back as ARGB8888
  // pixels, row-major, without presenting. Tests use it to check the layout;
  // the size is the renderer's output size (the window size under the dummy
  // driver).
  std::vector<std::uint32_t> readComposite(int& width, int& height);
  // The frame a view last rendered, which is what it shows.
  const Framebuffer& viewFrame(std::size_t index) const { return *views_.at(index).frame; }

  std::size_t viewCount() const { return views_.size(); }
  std::size_t activeView() const { return active_; }
  bool quitRequested() const { return quit_; }
  // How many times the window was presented; tests use it to check that
  // unchanged frames are not presented again.
  std::uint64_t presentCount() const { return presents_; }
  // Whether cue sounds play (--sound, toggled by F10), and the bytes of audio
  // waiting to be played; 0 while sound is off.
  bool soundOn() const { return sound_ != nullptr; }
  std::uint32_t queuedAudioBytes() const { return sound_ ? sound_->queuedBytes() : 0; }
  // Whether view `view`'s voice is still playing a cue (SoundOutput); false
  // while sound is off. For tests.
  bool voiceActive(std::size_t view) const { return sound_ != nullptr && sound_->voiceActive(view); }

 private:
  struct View {
    std::string player;      // "p1", "p2"
    std::string fixedRole;   // from --role/--roles; empty: role selection
    std::unique_ptr<host::HostStorage> disk;
    // The disk, or with --compiled the compiler in front of it.
    std::unique_ptr<host::CompilingStorage> compiling;
    std::unique_ptr<host::HostStorage> saves;
    std::string loggedCompileError;  // the last compile error logged
    std::unique_ptr<Game> game;  // declared after its storages: destroyed first
    std::unique_ptr<Framebuffer> frame;
    SDL_Texture* texture = nullptr;
  };

  Simulator(const SimOptions& options, std::uint32_t presentIntervalMs);
  bool initialise(std::string& error, int& exitCode);
  void runCommand(SimCommand command);
  void setActive(std::size_t index);
  // Opens audio for the views (sound on), logging why if it can't.
  void startSound();
  // Hands every view's cues to its voice, or drops them while sound is off.
  void playCues();
  // With --compiled: logs each view's newest compile error, once.
  void logCompileErrors();
  void updateTitle();
  void compose();
  // True when a game or the chrome has something not yet presented.
  bool pending() const;
  // The role a view is playing: the game's choice once made, else --role.
  std::string roleId(const View& view) const;

  SimOptions options_;
  Layout layout_;
  std::vector<View> views_;
  std::size_t active_ = 0;
  bool quit_ = false;
  bool chromeDirty_ = true;  // highlight or window contents need redrawing
  PresentPacer pacer_;
  std::uint64_t presents_ = 0;
  std::uint64_t lastTicks_ = 0;
  unsigned screenshotCounter_ = 0;
  std::string title_;
  bool sdlStarted_ = false;
  SDL_Window* window_ = nullptr;
  SDL_Renderer* renderer_ = nullptr;
  std::unique_ptr<SoundOutput> sound_;  // null while sound is off
};

}  // namespace tandem::desktop

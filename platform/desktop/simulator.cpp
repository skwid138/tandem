#include "simulator.hpp"

#include <algorithm>
#include <ctime>
#include <iostream>
#include <limits>

#include "png_writer.hpp"
#include "terminal_text.hpp"

namespace tandem::desktop {

namespace {

constexpr const char* kProgram = "tandem-sim";
constexpr int kFrameWaitMs = 16;  // about 60 frames a second while animating

// The simulator's own chrome, around the game frames.
constexpr SDL_Color kBackground{24, 24, 28, 255};
constexpr SDL_Color kInactiveFrame{70, 70, 80, 255};
constexpr SDL_Color kActiveFrame{255, 190, 40, 255};

std::string localTimestamp() {
  const std::time_t now = std::time(nullptr);
  // std::localtime is not thread-safe; the simulator has one thread.
  const std::tm* local = std::localtime(&now);
  char text[32] = "unknown-time";
  if (local != nullptr) {
    std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", local);
  }
  return text;
}

// Log lines quote role ids, which come from content or the command line;
// neither may reach the terminal raw.
void logLine(const std::string& message) {
  std::cerr << kProgram << ": " << host::printableForTerminal(message) << "\n";
}

void fill(SDL_Renderer* renderer, const Rect& rect, SDL_Color color) {
  SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
  const SDL_Rect r{rect.x, rect.y, rect.w, rect.h};
  SDL_RenderFillRect(renderer, &r);
}

}  // namespace

Simulator::CreateResult Simulator::create(const SimOptions& options, std::uint32_t presentIntervalMs) {
  CreateResult result;
  std::unique_ptr<Simulator> simulator(new Simulator(options, presentIntervalMs));
  if (simulator->initialise(result.error, result.exitCode)) {
    result.simulator = std::move(simulator);
  }
  return result;
}

Simulator::Simulator(const SimOptions& options, std::uint32_t presentIntervalMs)
    : options_(options),
      layout_(computeLayout(static_cast<int>(options.roles.size()), options.scale)),
      pacer_(presentIntervalMs) {}

Simulator::~Simulator() {
  sound_.reset();  // before SDL_Quit below
  for (auto& view : views_) {
    if (view.texture != nullptr) {
      SDL_DestroyTexture(view.texture);
    }
  }
  views_.clear();
  if (renderer_ != nullptr) {
    SDL_DestroyRenderer(renderer_);
  }
  if (window_ != nullptr) {
    SDL_DestroyWindow(window_);
  }
  if (sdlStarted_) {
    SDL_Quit();
  }
}

bool Simulator::initialise(std::string& error, int& exitCode) {
  SDL_SetMainReady();
  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    error = std::string("SDL video could not start: ") + SDL_GetError();
    exitCode = 3;
    return false;
  }
  sdlStarted_ = true;
  exitCode = 1;

  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
  window_ = SDL_CreateWindow(kProgram, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, layout_.windowWidth,
                             layout_.windowHeight, SDL_WINDOW_ALLOW_HIGHDPI);
  if (window_ == nullptr) {
    error = std::string("cannot create the window: ") + SDL_GetError();
    return false;
  }
  renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
  if (renderer_ == nullptr) {
    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
  }
  if (renderer_ == nullptr) {
    error = std::string("cannot create a renderer: ") + SDL_GetError();
    return false;
  }
  // Draw in window coordinates whatever the display's pixel density, and
  // scale only by whole pixels, so every device pixel stays a sharp square.
  SDL_RenderSetLogicalSize(renderer_, layout_.windowWidth, layout_.windowHeight);
  SDL_RenderSetIntegerScale(renderer_, SDL_TRUE);

  for (std::size_t i = 0; i < options_.roles.size(); ++i) {
    View view;
    view.player = playerLabel(i);
    view.fixedRole = options_.roles[i];
    view.disk = std::make_unique<host::HostStorage>(options_.contentRoot);
    if (options_.compiled) {
      view.compiling = std::make_unique<host::CompilingStorage>(*view.disk);
    }
    view.saves = std::make_unique<host::HostStorage>(savesRootFor(options_, i));
    view.frame = std::make_unique<Framebuffer>();
    Game::Options gameOptions{options_.library ? std::string() : options_.adventure, view.fixedRole,
                              options_.library};
    gameOptions.compiledRoles = options_.compiled;
    Storage& content = view.compiling ? static_cast<Storage&>(*view.compiling) : *view.disk;
    view.game = std::make_unique<Game>(content, *view.saves, gameOptions);
    // RGB565 in host byte order is exactly the engine's framebuffer format,
    // so frames upload without conversion.
    view.texture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, kScreenWidth,
                                     kScreenHeight);
    views_.push_back(std::move(view));
    if (views_.back().texture == nullptr) {
      error = std::string("cannot create a texture: ") + SDL_GetError();
      return false;
    }
  }

  if (options_.sound) {
    startSound();
  }
  SDL_StartTextInput();
  lastTicks_ = SDL_GetTicks64();
  updateTitle();
  for (std::size_t i = 0; i < views_.size(); ++i) {
    const std::string start = options_.library               ? "library"
                              : views_[i].fixedRole.empty() ? "role selection"
                                                            : views_[i].fixedRole;
    logLine(views_[i].player + ": " + start + (options_.compiled ? ", roles from compiled packages" : "") +
            ", saves in " + savesRootFor(options_, i).string());
  }
  exitCode = 0;
  return true;
}

int Simulator::run() {
  std::uint64_t frames = 0;
  while (!quit_) {
    // Sleep until input arrives, or until a pending present is due.
    frame(static_cast<int>(pacer_.waitMs(SDL_GetTicks64(), pending(), kFrameWaitMs)));
    ++frames;
    if (options_.frames != 0 && frames >= options_.frames) {
      break;
    }
  }
  return 0;
}

void Simulator::frame(int waitMs) {
  SDL_Event event;
  if (SDL_WaitEventTimeout(&event, waitMs) != 0) {
    handleEvent(event);
    while (SDL_PollEvent(&event) != 0) {
      handleEvent(event);
    }
  }

  const std::uint64_t now = SDL_GetTicks64();
  const std::uint64_t elapsed = now - lastTicks_;
  lastTicks_ = now;
  if (elapsed > 0) {
    const auto ms = static_cast<std::uint32_t>(std::min<std::uint64_t>(elapsed, std::numeric_limits<std::uint32_t>::max()));
    for (auto& view : views_) {
      view.game->tick(ms);
    }
  }
  playCues();
  logCompileErrors();

  // A game renders only when it is about to be presented: until then its
  // needsRender() stays true, so the latest state is what gets shown.
  if (!pacer_.mayPresent(now, pending())) {
    return;
  }
  for (auto& view : views_) {
    if (view.game->needsRender()) {
      view.game->render(*view.frame);
      SDL_UpdateTexture(view.texture, nullptr, view.frame->data(), kScreenWidth * static_cast<int>(sizeof(Rgb565)));
    }
  }
  compose();
  SDL_RenderPresent(renderer_);
  pacer_.presented(now);
  ++presents_;
  chromeDirty_ = false;
  updateTitle();
}

void Simulator::logCompileErrors() {
  // The game names the package that couldn't be read; the compiler's own
  // message (the TOML's file and line) goes to the log, once per change.
  for (auto& view : views_) {
    if (view.compiling && view.compiling->lastError() != view.loggedCompileError) {
      view.loggedCompileError = view.compiling->lastError();
      if (!view.loggedCompileError.empty()) {
        logLine(view.player + ": the compiler: " + view.loggedCompileError);
      }
    }
  }
}

bool Simulator::pending() const {
  if (chromeDirty_) {
    return true;
  }
  for (const auto& view : views_) {
    if (view.game->needsRender()) {
      return true;
    }
  }
  return false;
}

void Simulator::compose() {
  SDL_SetRenderDrawColor(renderer_, kBackground.r, kBackground.g, kBackground.b, kBackground.a);
  SDL_RenderClear(renderer_);
  for (std::size_t i = 0; i < views_.size(); ++i) {
    const Rect& r = layout_.views[i];
    fill(renderer_, highlightRect(r), i == active_ ? kActiveFrame : kInactiveFrame);
    const SDL_Rect destination{r.x, r.y, r.w, r.h};
    SDL_RenderCopy(renderer_, views_[i].texture, nullptr, &destination);
  }
}

std::vector<std::uint32_t> Simulator::readComposite(int& width, int& height) {
  compose();
  width = 0;
  height = 0;
  SDL_GetRendererOutputSize(renderer_, &width, &height);
  std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
  if (pixels.empty() ||
      SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), width * 4) != 0) {
    pixels.clear();
  }
  return pixels;
}

void Simulator::handleEvent(const SDL_Event& event) {
  switch (event.type) {
    case SDL_QUIT:
      quit_ = true;
      break;
    case SDL_WINDOWEVENT:
      if (event.window.event == SDL_WINDOWEVENT_EXPOSED || event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
          event.window.event == SDL_WINDOWEVENT_RESTORED) {
        chromeDirty_ = true;
      }
      break;
    case SDL_KEYDOWN: {
      const SDL_Keysym& key = event.key.keysym;
      const SimCommand command = simCommandFor(key.sym, key.mod, event.key.repeat != 0);
      if (command != SimCommand::None) {
        runCommand(command);
      } else if (const auto gameKey = gameKeyFor(key.sym, key.mod)) {
        views_[active_].game->handleKey(*gameKey);
      }
      break;
    }
    case SDL_TEXTINPUT:
      for (const KeyEvent& key : gameKeysForText(event.text.text)) {
        views_[active_].game->handleKey(key);
      }
      break;
    case SDL_MOUSEBUTTONDOWN:
      if (event.button.button == SDL_BUTTON_LEFT) {
        const int index = viewAt(layout_, event.button.x, event.button.y);
        if (index >= 0) {
          setActive(static_cast<std::size_t>(index));
        }
      }
      break;
    default:
      break;
  }
}

void Simulator::runCommand(SimCommand command) {
  View& active = views_[active_];
  switch (command) {
    case SimCommand::None:
      break;
    case SimCommand::SelectLeft:
      setActive(0);
      break;
    case SimCommand::SelectRight:
      setActive(1);
      break;
    case SimCommand::ReloadActive:
      active.game->reloadContent();
      logLine(active.player + ": content reloaded");
      break;
    case SimCommand::ReloadBoth:
      for (auto& view : views_) {
        view.game->reloadContent();
      }
      logLine("content reloaded in every view");
      break;
    case SimCommand::ResetActive:
      // A reset that couldn't save the fresh state leaves the old slots in
      // place, so the old progress may come back after a restart.
      if (active.game->resetProgress()) {
        logLine(active.player + ": progress reset");
      } else {
        logLine(active.player + ": reset failed: old progress may return");
      }
      break;
    case SimCommand::ToggleSound:
      if (sound_) {
        sound_.reset();
        logLine("sound off");
      } else {
        startSound();
      }
      break;
    case SimCommand::Screenshot:
      saveScreenshots();
      break;
    case SimCommand::Quit:
      quit_ = true;
      break;
  }
}

void Simulator::startSound() {
  std::string error;
  sound_ = SoundOutput::open(views_.size(), error);
  logLine(sound_ ? std::string("sound on") : "sound unavailable: " + error);
}

void Simulator::playCues() {
  Cue cues[16];
  for (std::size_t i = 0; i < views_.size(); ++i) {
    for (std::size_t n = views_[i].game->takeCues(cues, 16); n > 0; n = views_[i].game->takeCues(cues, 16)) {
      for (std::size_t c = 0; c < n && sound_; ++c) {
        sound_->cue(i, cues[c]);
      }
    }
  }
  if (sound_) {
    sound_->update();
  }
}

void Simulator::setActive(std::size_t index) {
  if (index < views_.size() && index != active_) {
    active_ = index;
    chromeDirty_ = true;
  }
}

std::string Simulator::roleId(const View& view) const {
  const std::string chosen = view.game->snapshot().roleId;
  return chosen.empty() ? view.fixedRole : chosen;
}

void Simulator::updateTitle() {
  std::string title = kProgram;
  for (std::size_t i = 0; i < views_.size(); ++i) {
    const std::string role = roleId(views_[i]);
    title += i == 0 ? " - " : " | ";
    title += views_[i].player + " " + (role.empty() ? "(choosing a role)" : role);
    if (i == active_ && views_.size() > 1) {
      title += " [active]";
    }
  }
  title = host::printableForTerminal(title);
  if (title != title_) {
    title_ = title;
    SDL_SetWindowTitle(window_, title_.c_str());
  }
}

std::vector<std::filesystem::path> Simulator::saveScreenshots() {
  std::vector<std::filesystem::path> written;
  const std::string stamp = localTimestamp();
  const unsigned counter = ++screenshotCounter_;
  for (const auto& view : views_) {
    // The last rendered frame: exactly what the view shows.
    const auto path =
        std::filesystem::path(options_.screenshotsDir) / screenshotFileName(stamp, counter, view.player, roleId(view));
    if (host::writePng(*view.frame, path)) {
      written.push_back(path);
      logLine("saved " + path.string());
    } else {
      logLine("error: cannot write " + path.string());
    }
  }
  return written;
}

}  // namespace tandem::desktop

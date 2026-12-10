// Placeholder implementation of the Game facade, so the platform backends can
// be built and wired up before the engine core lands. It draws a fixed
// pattern and ignores input. The engine-core branch replaces this file.

#include "tandem/game.hpp"
#include "tandem/walkthrough.hpp"

namespace tandem {

struct Game::Impl {
  bool dirty = true;
};

Game::Game(Storage& /*content*/, Storage& /*saves*/, Options /*options*/) : impl_(new Impl) {}
Game::~Game() = default;

void Game::handleKey(const KeyEvent& /*event*/) {}
void Game::tick(std::uint32_t /*elapsedMs*/) {}

void Game::render(Framebuffer& frame) {
  frame.fill(rgb565(16, 24, 40));
  // A 1-pixel border marks the exact screen edges for backend checks.
  for (int x = 0; x < kScreenWidth; ++x) {
    frame.setPixel(x, 0, rgb565(255, 255, 255));
    frame.setPixel(x, kScreenHeight - 1, rgb565(255, 255, 255));
  }
  for (int y = 0; y < kScreenHeight; ++y) {
    frame.setPixel(0, y, rgb565(255, 255, 255));
    frame.setPixel(kScreenWidth - 1, y, rgb565(255, 255, 255));
  }
  impl_->dirty = false;
}

bool Game::needsRender() const { return impl_->dirty; }
void Game::reloadContent() { impl_->dirty = true; }
void Game::resetProgress() { impl_->dirty = true; }

GameSnapshot Game::snapshot() const {
  GameSnapshot s;
  s.screen = "error";
  s.error = "engine not implemented yet";
  return s;
}

WalkthroughResult runWalkthrough(Storage& /*content*/, const std::string& /*adventureDir*/,
                                 const std::string& /*roleId*/) {
  WalkthroughResult r;
  r.message = "engine not implemented yet";
  return r;
}

}  // namespace tandem

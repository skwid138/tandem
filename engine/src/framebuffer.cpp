#include "tandem/framebuffer.hpp"

#include <algorithm>
#include <cstddef>

namespace tandem {

namespace {
bool inBounds(int x, int y) { return x >= 0 && y >= 0 && x < kScreenWidth && y < kScreenHeight; }
std::size_t indexOf(int x, int y) { return static_cast<std::size_t>(y * kScreenWidth + x); }
}  // namespace

Framebuffer::Framebuffer() : pixels_(static_cast<std::size_t>(kScreenWidth * kScreenHeight), 0) {}

void Framebuffer::fill(Rgb565 color) { std::fill(pixels_.begin(), pixels_.end(), color); }

void Framebuffer::setPixel(int x, int y, Rgb565 color) {
  if (inBounds(x, y)) {
    pixels_[indexOf(x, y)] = color;
  }
}

Rgb565 Framebuffer::pixel(int x, int y) const { return inBounds(x, y) ? pixels_[indexOf(x, y)] : 0; }

}  // namespace tandem

#pragma once

#include <cstdint>
#include <vector>

namespace tandem {

// The Cardputer ADV's display, used in landscape.
inline constexpr int kScreenWidth = 240;
inline constexpr int kScreenHeight = 135;

// RGB565 is the panel's native format. Pixels are stored in host byte order;
// a platform backend swaps bytes if its panel interface needs that.
using Rgb565 = std::uint16_t;

constexpr Rgb565 rgb565(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
  return static_cast<Rgb565>(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

// The engine draws every frame into this buffer, and platforms only present
// it. That keeps the simulator pixel-identical to the device and lets tests
// inspect pixels. It holds 64,800 bytes: create it once, never on the stack.
class Framebuffer {
 public:
  Framebuffer();

  int width() const { return kScreenWidth; }
  int height() const { return kScreenHeight; }

  void fill(Rgb565 color);
  // Out-of-bounds writes are ignored, so drawing code can clip by omission.
  void setPixel(int x, int y, Rgb565 color);
  // Out-of-bounds reads return 0 (black).
  Rgb565 pixel(int x, int y) const;

  // Row-major, width() * height() pixels.
  const Rgb565* data() const { return pixels_.data(); }

 private:
  std::vector<Rgb565> pixels_;
};

}  // namespace tandem

#include "draw.hpp"

#include <cstdint>

#include "font.hpp"

namespace tandem::detail {

void fillRect(Framebuffer& frame, int x, int y, int w, int h, Rgb565 color) {
  for (int yy = y; yy < y + h; ++yy) {
    for (int xx = x; xx < x + w; ++xx) {
      frame.setPixel(xx, yy, color);
    }
  }
}

int drawText(Framebuffer& frame, int x, int y, std::string_view text, Rgb565 color) {
  for (char c : text) {
    const std::uint8_t* rows = glyphRows(c);
    for (int row = 0; row < kGlyphHeight; ++row) {
      const std::uint8_t bits = rows[row];
      if (bits == 0) {
        continue;
      }
      for (int col = 0; col < kGlyphWidth; ++col) {
        if ((bits & (0x80u >> col)) != 0) {
          frame.setPixel(x + col, y + row, color);
        }
      }
    }
    x += kGlyphWidth;
  }
  return x;
}

}  // namespace tandem::detail

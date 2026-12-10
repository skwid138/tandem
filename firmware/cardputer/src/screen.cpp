#include "screen.hpp"

#include <M5Unified.h>

#include <cstring>

#include "version.hpp"

namespace tandem::cardputer {

void presentFrame(const Framebuffer& frame) {
  // rgb565_t tells M5GFX the data is host order. A plain uint16_t* would be
  // taken as already byte-swapped (swap565_t) unless setSwapBytes(true).
  M5.Display.pushImage(0, 0, frame.width(), frame.height(), reinterpret_cast<const lgfx::rgb565_t*>(frame.data()));
}

namespace {

void beginScreen(const char* title) {
  auto& d = M5.Display;
  d.startWrite();
  d.fillScreen(TFT_BLACK);
  d.setTextFont(1);  // 6 x 8 pixels: 40 columns, 16 rows
  d.setTextSize(1);
  d.setTextWrap(false);
  d.setTextColor(TFT_YELLOW, TFT_BLACK);
  d.drawString(title, 4, 4);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
}

void endScreen() {
  auto& d = M5.Display;
  d.setTextColor(TFT_DARKGREY, TFT_BLACK);
  d.drawString(kFirmwareVersion, 4, d.height() - 12);
  d.endWrite();
}

}  // namespace

void showMessage(const char* title, std::initializer_list<const char*> lines) {
  beginScreen(title);
  int y = 20;
  for (const char* line : lines) {
    M5.Display.drawString(line, 4, y);
    y += 10;
  }
  endScreen();
}

void showText(const char* title, const char* text) {
  beginScreen(title);
  int y = 20;
  const char* line = text;
  char buf[41];
  while (*line != '\0' && y < M5.Display.height() - 20) {
    std::size_t n = 0;
    while (line[n] != '\0' && line[n] != '\n') ++n;
    const std::size_t shown = n < sizeof buf - 1 ? n : sizeof buf - 1;
    std::memcpy(buf, line, shown);
    buf[shown] = '\0';
    M5.Display.drawString(buf, 4, y);
    y += 10;
    line += n;
    if (*line == '\n') ++line;
  }
  endScreen();
}

}  // namespace tandem::cardputer

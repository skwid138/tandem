#pragma once

#include <initializer_list>

#include "tandem/framebuffer.hpp"

namespace tandem::cardputer {

// Copies the engine's frame to the ST7789 panel (ADR-0002). The frame holds
// host-order RGB565 and the panel wants big-endian, so M5GFX swaps bytes while
// it streams the 64,800 bytes over SPI at 40 MHz (about 13 ms) [HW: measure].
void presentFrame(const Framebuffer& frame);

// A plain text screen drawn with M5GFX's built-in font, for the adapter's own
// messages (boot, missing SD card or content, probe reports): the engine and
// its font may not be usable at that point. Lines longer than the screen are
// cut; the last line is the firmware version.
void showMessage(const char* title, std::initializer_list<const char*> lines);

// The same, for a block of text with '\n' line breaks.
void showText(const char* title, const char* text);

}  // namespace tandem::cardputer

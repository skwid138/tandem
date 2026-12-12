#pragma once

// Drawing primitives and the palette. Everything clips through
// Framebuffer::setPixel, so callers may draw partly off screen.

#include <string_view>

#include "tandem/framebuffer.hpp"

namespace tandem::detail {

// A dark theme: light text on near-black reads well on the small IPS panel
// and keeps most pixels dark [I; check on the device: HW].
namespace palette {
inline constexpr Rgb565 kBackground = rgb565(12, 16, 28);
inline constexpr Rgb565 kText = rgb565(230, 228, 216);
inline constexpr Rgb565 kDim = rgb565(150, 160, 178);
inline constexpr Rgb565 kHeading = rgb565(255, 214, 140);
inline constexpr Rgb565 kInput = rgb565(140, 220, 160);
inline constexpr Rgb565 kTitleBar = rgb565(34, 60, 96);
inline constexpr Rgb565 kEndingBar = rgb565(112, 84, 24);
inline constexpr Rgb565 kErrorBar = rgb565(150, 34, 34);
inline constexpr Rgb565 kTitleText = rgb565(255, 255, 255);
inline constexpr Rgb565 kSelectedBack = rgb565(64, 104, 156);
inline constexpr Rgb565 kSelectedText = rgb565(255, 255, 255);
// A selected entry that is dimmed (an adventure that can't be played): it
// stays visibly dimmer than kSelectedText on kSelectedBack.
inline constexpr Rgb565 kSelectedDim = rgb565(176, 190, 210);
inline constexpr Rgb565 kFooterBack = rgb565(22, 28, 42);
inline constexpr Rgb565 kFooterText = rgb565(140, 150, 170);
inline constexpr Rgb565 kWarning = rgb565(255, 120, 100);
inline constexpr Rgb565 kScrollTrack = rgb565(40, 48, 64);
inline constexpr Rgb565 kScrollThumb = rgb565(150, 160, 178);
}  // namespace palette

void fillRect(Framebuffer& frame, int x, int y, int w, int h, Rgb565 color);

// Draws the set pixels of each glyph; the background shows through. Returns
// the x after the last glyph.
int drawText(Framebuffer& frame, int x, int y, std::string_view text, Rgb565 color);

}  // namespace tandem::detail

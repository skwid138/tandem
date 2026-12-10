#pragma once

#include <vector>

namespace tandem::desktop {

struct Rect {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
};

// Space around each view, in window pixels; the active-view highlight is
// drawn inside it.
inline constexpr int kViewPadding = 16;
inline constexpr int kHighlightWidth = 4;

// The window: views side by side, left to right, each the exact 240x135 frame
// at an integer scale so every device pixel is a crisp square.
struct Layout {
  int windowWidth = 0;
  int windowHeight = 0;
  std::vector<Rect> views;
};

Layout computeLayout(int viewCount, int scale);

// The view's rectangle grown by kHighlightWidth on every side.
Rect highlightRect(const Rect& view);

// The view whose column contains window x coordinate `x` (columns meet
// halfway between views), or -1 outside the window.
int viewAt(const Layout& layout, int x, int y);

}  // namespace tandem::desktop

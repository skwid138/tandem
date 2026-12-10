#include "view_layout.hpp"

#include "tandem/framebuffer.hpp"

namespace tandem::desktop {

Layout computeLayout(int viewCount, int scale) {
  Layout layout;
  const int w = kScreenWidth * scale;
  const int h = kScreenHeight * scale;
  for (int i = 0; i < viewCount; ++i) {
    layout.views.push_back(Rect{kViewPadding + i * (w + kViewPadding), kViewPadding, w, h});
  }
  layout.windowWidth = viewCount * w + (viewCount + 1) * kViewPadding;
  layout.windowHeight = h + 2 * kViewPadding;
  return layout;
}

Rect highlightRect(const Rect& view) {
  return Rect{view.x - kHighlightWidth, view.y - kHighlightWidth, view.w + 2 * kHighlightWidth,
              view.h + 2 * kHighlightWidth};
}

int viewAt(const Layout& layout, int x, int y) {
  if (x < 0 || y < 0 || x >= layout.windowWidth || y >= layout.windowHeight) {
    return -1;
  }
  for (std::size_t i = 0; i < layout.views.size(); ++i) {
    const Rect& v = layout.views[i];
    // A column runs from halfway into the padding on its left to halfway into
    // the padding on its right; the outer edges belong to the outer views.
    const bool last = i + 1 == layout.views.size();
    const int right = last ? layout.windowWidth : v.x + v.w + kViewPadding / 2;
    if (x < right) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

}  // namespace tandem::desktop

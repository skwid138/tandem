#include <doctest.h>

#include "view_layout.hpp"

using tandem::desktop::computeLayout;
using tandem::desktop::highlightRect;
using tandem::desktop::kHighlightWidth;
using tandem::desktop::kViewPadding;
using tandem::desktop::viewAt;

TEST_CASE("each view is the exact frame at an integer scale") {
  for (int scale = 1; scale <= 8; ++scale) {
    const auto layout = computeLayout(2, scale);
    REQUIRE(layout.views.size() == 2);
    for (const auto& v : layout.views) {
      CHECK(v.w == 240 * scale);
      CHECK(v.h == 135 * scale);
    }
  }
}

TEST_CASE("two views sit side by side with padding, inside the window") {
  const auto layout = computeLayout(2, 3);
  const auto& left = layout.views[0];
  const auto& right = layout.views[1];
  CHECK(left.x == kViewPadding);
  CHECK(left.y == kViewPadding);
  CHECK(right.x == left.x + left.w + kViewPadding);
  CHECK(right.y == left.y);
  CHECK(layout.windowWidth == right.x + right.w + kViewPadding);
  CHECK(layout.windowHeight == left.y + left.h + kViewPadding);
  CHECK(layout.windowWidth == 2 * 720 + 3 * kViewPadding);
  CHECK(layout.windowHeight == 405 + 2 * kViewPadding);
}

TEST_CASE("one view gets a window of its own size") {
  const auto layout = computeLayout(1, 2);
  REQUIRE(layout.views.size() == 1);
  CHECK(layout.windowWidth == 480 + 2 * kViewPadding);
  CHECK(layout.windowHeight == 270 + 2 * kViewPadding);
}

TEST_CASE("the highlight surrounds its view and stays in the padding") {
  static_assert(kHighlightWidth < kViewPadding / 2, "highlights of neighbouring views must not touch");
  const auto layout = computeLayout(2, 1);
  for (const auto& v : layout.views) {
    const auto h = highlightRect(v);
    CHECK(h.x == v.x - kHighlightWidth);
    CHECK(h.y == v.y - kHighlightWidth);
    CHECK(h.w == v.w + 2 * kHighlightWidth);
    CHECK(h.h == v.h + 2 * kHighlightWidth);
    CHECK(h.x >= 0);
    CHECK(h.y >= 0);
    CHECK(h.x + h.w <= layout.windowWidth);
    CHECK(h.y + h.h <= layout.windowHeight);
  }
  CHECK(highlightRect(layout.views[0]).x + highlightRect(layout.views[0]).w < highlightRect(layout.views[1]).x);
}

TEST_CASE("a click selects the view whose column it lands in") {
  const auto layout = computeLayout(2, 3);
  const auto& left = layout.views[0];
  const auto& right = layout.views[1];
  CHECK(viewAt(layout, 0, 0) == 0);
  CHECK(viewAt(layout, left.x + 10, left.y + 10) == 0);
  CHECK(viewAt(layout, left.x + left.w + kViewPadding / 2 - 1, 5) == 0);
  CHECK(viewAt(layout, left.x + left.w + kViewPadding / 2, 5) == 1);
  CHECK(viewAt(layout, right.x + right.w - 1, right.y + right.h - 1) == 1);
  CHECK(viewAt(layout, layout.windowWidth - 1, layout.windowHeight - 1) == 1);
  CHECK(viewAt(layout, layout.windowWidth, 5) == -1);
  CHECK(viewAt(layout, -1, 5) == -1);
  CHECK(viewAt(layout, 5, layout.windowHeight) == -1);

  const auto single = computeLayout(1, 3);
  CHECK(viewAt(single, single.windowWidth - 1, 0) == 0);
}

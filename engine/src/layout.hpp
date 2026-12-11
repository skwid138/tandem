#pragma once

// Screen geometry and text layout. A screen is a title bar, a body of text
// rows and a footer; the body is a list of Lines that the renderer and
// Game::screenText() both draw from, so tests can read what is on screen.

#include <cstdint>
#include <string_view>
#include <vector>

#include "font.hpp"
#include "tandem/framebuffer.hpp"

namespace tandem::detail {

// 6 px glyphs, a 3 px margin on the left and a 2 px scroll bar on the right:
// 39 columns. The content format's limits (titles 38, labels 36 plus "N. ")
// fit on one row.
inline constexpr int kMarginX = 3;
inline constexpr int kColumns = 39;
inline constexpr int kLineHeight = kGlyphHeight;
inline constexpr int kTitleBarHeight = 12;
inline constexpr int kTitleTextY = 1;
inline constexpr int kBodyTop = 13;
inline constexpr int kBodyRows = 11;
inline constexpr int kFooterTop = kBodyTop + kBodyRows * kLineHeight + 1;  // 124
inline constexpr int kFooterHeight = kScreenHeight - kFooterTop;          // 11
inline constexpr int kFooterTextY = kFooterTop + 1;
inline constexpr int kScrollBarX = 238;
inline constexpr int kScrollBarWidth = 2;
// Columns taken by an entry number, "1. " or "12.".
inline constexpr int kNumberColumns = 3;
// A list of ten entries or more numbers them in four columns (" 9. ",
// "10. "), so a two-digit number keeps its gap.
inline constexpr int kWideNumberColumns = 4;

enum class Style : std::uint8_t { Text, Dim, Heading, Input };

// One body row. `text` points into storage that outlives the layout: the
// content model or the game's own buffers. Rebuilt when the screen changes,
// never per frame.
struct Line {
  const char* text = nullptr;
  std::uint16_t length = 0;
  std::uint8_t indent = 0;  // columns
  Style style = Style::Text;
  std::int16_t entry = -1;  // selectable entry this row belongs to, or -1
  std::uint8_t number = 0;  // when nonzero, "N. " is drawn in the indent
};

// Greedy word wrap of one paragraph (no '\n') at spaces, into rows of at most
// `width` columns. A word longer than a row is split. Rows copy `proto`'s
// style, indent, entry and number (the number only on the first row).
void wrapParagraph(std::string_view text, int width, const Line& proto, std::vector<Line>& out);

// Wraps text whose paragraphs are separated by '\n', with an empty row
// between paragraphs. The width is kColumns minus the indent.
void appendText(std::string_view text, const Line& proto, std::vector<Line>& out);

void appendBlank(std::vector<Line>& out);

}  // namespace tandem::detail

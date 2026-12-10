#include "layout.hpp"

#include <cstddef>

namespace tandem::detail {

void wrapParagraph(std::string_view text, int width, const Line& proto, std::vector<Line>& out) {
  const std::size_t w = width < 1 ? 1 : static_cast<std::size_t>(width);
  bool first = true;
  std::size_t pos = 0;
  auto emit = [&](std::size_t begin, std::size_t end) {
    Line line = proto;
    line.text = text.data() + begin;
    line.length = static_cast<std::uint16_t>(end - begin);
    line.number = first ? proto.number : 0;
    first = false;
    out.push_back(line);
  };
  while (pos < text.size()) {
    while (pos < text.size() && text[pos] == ' ') {
      ++pos;
    }
    if (pos >= text.size()) {
      break;
    }
    if (text.size() - pos <= w) {
      emit(pos, text.size());
      break;
    }
    // text[pos + w] == ' ' means the row [pos, pos + w) ends exactly at a word.
    std::size_t brk = pos + w;
    while (brk > pos && text[brk] != ' ') {
      --brk;
    }
    if (brk == pos) {
      emit(pos, pos + w);  // one word wider than the row
      pos += w;
      continue;
    }
    std::size_t end = brk;
    while (end > pos && text[end - 1] == ' ') {
      --end;
    }
    emit(pos, end);
    pos = brk + 1;
  }
  if (first) {
    // An empty paragraph still takes a row, so numbered entries stay visible.
    emit(0, 0);
  }
}

void appendText(std::string_view text, const Line& proto, std::vector<Line>& out) {
  const int width = kColumns - proto.indent;
  std::size_t start = 0;
  bool firstParagraph = true;
  while (start <= text.size()) {
    std::size_t end = text.find('\n', start);
    if (end == std::string_view::npos) {
      end = text.size();
    }
    if (!firstParagraph) {
      appendBlank(out);
    }
    Line p = proto;
    if (!firstParagraph) {
      p.number = 0;
    }
    wrapParagraph(text.substr(start, end - start), width, p, out);
    firstParagraph = false;
    start = end + 1;
  }
}

void appendBlank(std::vector<Line>& out) { out.push_back(Line{}); }

}  // namespace tandem::detail

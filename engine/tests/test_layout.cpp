#include <doctest.h>

#include <string>
#include <vector>

#include "layout.hpp"

using namespace tandem::detail;

namespace {
std::vector<std::string> wrap(const std::string& text, int width, int indent = 0) {
  std::vector<Line> lines;
  Line proto;
  proto.indent = static_cast<std::uint8_t>(indent);
  if (width > 0) {
    wrapParagraph(text, width, proto, lines);
  } else {
    appendText(text, proto, lines);
  }
  std::vector<std::string> out;
  for (const Line& l : lines) {
    out.emplace_back(l.text == nullptr ? "" : std::string(l.text, l.length));
  }
  return out;
}
using Rows = std::vector<std::string>;
}  // namespace

TEST_CASE("wrapping breaks at spaces and fills each row") {
  CHECK(wrap("the quick brown fox", 9) == Rows{"the quick", "brown fox"});
  CHECK(wrap("the quick brown fox", 10) == Rows{"the quick", "brown fox"});
  CHECK(wrap("the quick brown fox", 8) == Rows{"the", "quick", "brown", "fox"});
  CHECK(wrap("short", 39) == Rows{"short"});
  CHECK(wrap("exactly ten", 11) == Rows{"exactly ten"});
}

TEST_CASE("a word longer than a row is split") {
  CHECK(wrap("abcdefghij", 4) == Rows{"abcd", "efgh", "ij"});
  CHECK(wrap("a abcdefghij b", 4) == Rows{"a", "abcd", "efgh", "ij b"});
}

TEST_CASE("an empty paragraph is one empty row") { CHECK(wrap("", 10) == Rows{""}); }

TEST_CASE("paragraphs get an empty row between them and wrap at 39 columns minus the indent") {
  const std::string forty(40, 'x');
  CHECK(wrap("one\ntwo", 0) == Rows{"one", "", "two"});
  CHECK(wrap(forty, 0) == Rows{std::string(39, 'x'), "x"});
  CHECK(wrap(forty, 0, 3) == Rows{std::string(36, 'x'), "xxxx"});
}

TEST_CASE("only the first row of a numbered entry carries the number") {
  std::vector<Line> lines;
  Line proto;
  proto.number = 4;
  proto.entry = 2;
  wrapParagraph("alpha beta gamma", 6, proto, lines);
  REQUIRE(lines.size() == 3);
  CHECK(lines[0].number == 4);
  CHECK(lines[1].number == 0);
  CHECK(lines[2].entry == 2);
}

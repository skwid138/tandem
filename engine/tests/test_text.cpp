#include <doctest.h>

#include <string>

#include "text.hpp"

using tandem::detail::isIdentifier;
using tandem::detail::isTypeable;
using tandem::detail::normalizeAnswer;
using tandem::detail::normalizeLine;
using tandem::detail::normalizeText;

TEST_CASE("typographic characters become their ASCII forms") {
  CHECK(normalizeText("\xE2\x80\x98quoted\xE2\x80\x99") == "'quoted'");
  CHECK(normalizeText("\xE2\x80\x9Cquoted\xE2\x80\x9D") == "\"quoted\"");
  CHECK(normalizeText("1\xE2\x80\x93" "2") == "1-2");
  CHECK(normalizeText("wait\xE2\x80\x94what") == "wait--what");
  CHECK(normalizeText("and so\xE2\x80\xA6") == "and so...");
  CHECK(normalizeText("no\xC2\xA0" "break") == "no break");
}

TEST_CASE("other non-ASCII characters become '?'") {
  CHECK(normalizeText("caf\xC3\xA9") == "caf?");             // e acute, 2 bytes
  CHECK(normalizeText("\xE2\x82\xAC" "5") == "?5");          // euro sign, 3 bytes
  CHECK(normalizeText("a\xF0\x9F\x8C\xBF" "b") == "a?b");    // emoji, 4 bytes
  CHECK(normalizeText("bell\x07") == "bell?");               // control character
  CHECK(normalizeText("del\x7F") == "del?");
}

TEST_CASE("invalid UTF-8 never crashes and shows '?'") {
  CHECK(normalizeText("a\xFF" "b") == "a?b");
  CHECK(normalizeText("a\xC3") == "a?");                     // truncated sequence
  CHECK(normalizeText("\x80\x80") == "??");                  // stray continuation bytes
  CHECK(normalizeText("\xC0\xAF") == "??");                  // overlong '/'
  CHECK(normalizeText("\xED\xA0\x80") == "???");             // surrogate
}

TEST_CASE("a blank line starts a paragraph; single breaks and space runs collapse") {
  CHECK(normalizeText("one\ntwo") == "one two");
  CHECK(normalizeText("one   two\t\tthree") == "one two three");
  CHECK(normalizeText("first line\nstill first\n\nsecond") == "first line still first\nsecond");
  CHECK(normalizeText("a\n\n\n\nb") == "a\nb");
  CHECK(normalizeText("a\n   \n  b") == "a\nb");         // a line of spaces is blank
  CHECK(normalizeText("\n  leading and trailing  \n\n") == "leading and trailing");
  CHECK(normalizeText("crlf\r\nline\r\n\r\npara") == "crlf line\npara");
  CHECK(normalizeText("nbsp\xC2\xA0 \xC2\xA0run") == "nbsp run");
  CHECK(normalizeText("") == "");
  CHECK(normalizeText(" \n\t ") == "");
}

TEST_CASE("one-line fields turn paragraph breaks into spaces") {
  CHECK(normalizeLine("Reading\n\nRoom") == "Reading Room");
  CHECK(normalizeLine("  A   title ") == "A title");
}

TEST_CASE("answers are uppercased with all whitespace removed and nothing else changed") {
  CHECK(normalizeAnswer("fern") == "FERN");
  CHECK(normalizeAnswer(" f e r n ") == "FERN");
  CHECK(normalizeAnswer("4127") == "4127");
  CHECK(normalizeAnswer("o'clock!") == "O'CLOCK!");  // punctuation counts
  CHECK(normalizeAnswer("\tA\nb\r") == "AB");
}

TEST_CASE("answers must be typeable ASCII") {
  CHECK(isTypeable("FERN 42!"));
  CHECK_FALSE(isTypeable("caf\xC3\xA9"));
  CHECK_FALSE(isTypeable("it\xE2\x80\x99s"));  // a curly apostrophe can't be typed
  CHECK_FALSE(isTypeable("a\x01"));
}

TEST_CASE("identifiers match [a-z][a-z0-9_]*") {
  CHECK(isIdentifier("a"));
  CHECK(isIdentifier("reading_room"));
  CHECK(isIdentifier("tray3"));
  CHECK_FALSE(isIdentifier(""));
  CHECK_FALSE(isIdentifier("3tray"));
  CHECK_FALSE(isIdentifier("_x"));
  CHECK_FALSE(isIdentifier("Reading"));
  CHECK_FALSE(isIdentifier("show-if"));
  CHECK_FALSE(isIdentifier("a b"));
  CHECK_FALSE(isIdentifier("../x"));
}

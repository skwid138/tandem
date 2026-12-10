#include <doctest.h>

#include <string>

#include "terminal_text.hpp"

using tandem::host::printableForTerminal;

TEST_CASE("printable ASCII and ordinary UTF-8 pass through unchanged") {
  CHECK(printableForTerminal("archivist: step 3 (\"Open the book\") ~ \\ ok") ==
        "archivist: step 3 (\"Open the book\") ~ \\ ok");
  CHECK(printableForTerminal("caf\xC3\xA9 \xE2\x80\x94 \xF0\x9F\x8C\xB1") == "caf\xC3\xA9 \xE2\x80\x94 \xF0\x9F\x8C\xB1");
  CHECK(printableForTerminal("").empty());
}

TEST_CASE("C0 controls and DEL are escaped, so content can't drive the terminal") {
  CHECK(printableForTerminal("a\x1b[2Jb") == "a\\x1b[2Jb");  // clear screen
  CHECK(printableForTerminal("\x1b]0;title\x07") == "\\x1b]0;title\\x07");  // set window title
  CHECK(printableForTerminal("one\ntwo\r\tthree") == "one\\ntwo\\r\\tthree");
  CHECK(printableForTerminal(std::string("nul\0x\x7f", 6)) == "nul\\x00x\\x7f");
  CHECK(printableForTerminal("\x08\x0b\x0c\x1f") == "\\x08\\x0b\\x0c\\x1f");
}

TEST_CASE("C1 controls, bidi formatting and separators are escaped") {
  CHECK(printableForTerminal("\xC2\x9B" "31m") == "\\u009b31m");  // CSI as U+009B
  CHECK(printableForTerminal("\xC2\x80\xC2\x9F") == "\\u0080\\u009f");
  CHECK(printableForTerminal("x\xE2\x80\xAEy") == "x\\u202ey");  // right-to-left override
  CHECK(printableForTerminal("\xE2\x81\xA6\xE2\x81\xA9") == "\\u2066\\u2069");
  CHECK(printableForTerminal("\xE2\x80\x8E\xE2\x80\x8F\xD8\x9C") == "\\u200e\\u200f\\u061c");
  CHECK(printableForTerminal("\xE2\x80\xA8\xE2\x80\xA9") == "\\u2028\\u2029");
  // Neighbours of the escaped ranges are ordinary text.
  CHECK(printableForTerminal("\xC2\xA0\xE2\x80\xAF") == "\xC2\xA0\xE2\x80\xAF");
}

TEST_CASE("bytes that are not valid UTF-8 are escaped one by one") {
  CHECK(printableForTerminal("\xFF") == "\\xff");
  CHECK(printableForTerminal("a\xC3") == "a\\xc3");                 // truncated
  CHECK(printableForTerminal("\xC0\xAF") == "\\xc0\\xaf");          // overlong
  CHECK(printableForTerminal("\xED\xA0\x80") == "\\xed\\xa0\\x80");  // surrogate
  CHECK(printableForTerminal("\xF4\x90\x80\x80") == "\\xf4\\x90\\x80\\x80");  // above U+10FFFF
  CHECK(printableForTerminal("\xE2\x28\xA1") == "\\xe2(\\xa1");
}

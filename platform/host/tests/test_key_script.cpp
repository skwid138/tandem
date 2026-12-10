#include <doctest.h>

#include <string>
#include <vector>

#include "key_script.hpp"

using tandem::Key;
using tandem::host::describeStep;
using tandem::host::parseKeyScript;
using tandem::host::ScriptStep;

namespace {

// Renders steps back to script words, so expectations read like scripts.
std::string described(const std::vector<ScriptStep>& steps) {
  std::string out;
  for (const auto& s : steps) {
    if (!out.empty()) {
      out += ' ';
    }
    out += describeStep(s);
  }
  return out;
}

std::string errorOf(const char* script) {
  const auto r = parseKeyScript(script);
  CHECK_FALSE(r.ok);
  CHECK(r.steps.empty());
  return r.error;
}

bool contains(const std::string& haystack, const std::string& needle) {
  return haystack.find(needle) != std::string::npos;
}

}  // namespace

TEST_CASE("named keys map to their KeyEvents") {
  const auto r = parseKeyScript("enter esc up down left right tab bksp escape backspace");
  REQUIRE(r.ok);
  const std::vector<Key> expected = {Key::Enter, Key::Escape, Key::Up,     Key::Down,   Key::Left,
                                     Key::Right, Key::Tab,    Key::Backspace, Key::Escape, Key::Backspace};
  REQUIRE(r.steps.size() == expected.size());
  for (std::size_t i = 0; i < expected.size(); ++i) {
    CHECK(r.steps[i].kind == ScriptStep::Kind::Key);
    CHECK(r.steps[i].key.key == expected[i]);
    CHECK(r.steps[i].key.ch == 0);
  }
}

TEST_CASE("type: produces one Character key per character") {
  const auto r = parseKeyScript("type:hello");
  REQUIRE(r.ok);
  REQUIRE(r.steps.size() == 5);
  const std::string word = "hello";
  for (std::size_t i = 0; i < word.size(); ++i) {
    CHECK(r.steps[i].kind == ScriptStep::Kind::Key);
    CHECK(r.steps[i].key.key == Key::Character);
    CHECK(r.steps[i].key.ch == word[i]);
  }
}

TEST_CASE("quotes group words with spaces, wherever they start") {
  CHECK(described(parseKeyScript("\"type:two words\"").steps) == "type:t type:w type:o type:\" \" type:w type:o type:r type:d type:s");
  CHECK(described(parseKeyScript("type:\"a b\"").steps) == "type:a type:\" \" type:b");
  CHECK(described(parseKeyScript("type:a\"\"b").steps) == "type:a type:b");
}

TEST_CASE("escapes inside quotes type a quote or a backslash") {
  const auto r = parseKeyScript(R"("type:say \"hi\" \\o/")");
  REQUIRE(r.ok);
  std::string typed;
  for (const auto& s : r.steps) {
    typed += s.key.ch;
  }
  CHECK(typed == R"(say "hi" \o/)");
}

TEST_CASE("outside quotes a backslash and a hash inside a word are literal") {
  const auto r = parseKeyScript(R"(type:a\b type:#1)");
  REQUIRE(r.ok);
  std::string typed;
  for (const auto& s : r.steps) {
    typed += s.key.ch;
  }
  CHECK(typed == R"(a\b#1)");
}

TEST_CASE("space types a space, and wait: advances the clock") {
  const auto r = parseKeyScript("space wait:250 wait:0 wait:4294967295");
  REQUIRE(r.ok);
  REQUIRE(r.steps.size() == 4);
  CHECK(r.steps[0].key.key == Key::Character);
  CHECK(r.steps[0].key.ch == ' ');
  CHECK(r.steps[1].kind == ScriptStep::Kind::Wait);
  CHECK(r.steps[1].waitMs == 250);
  CHECK(r.steps[2].waitMs == 0);
  CHECK(r.steps[3].waitMs == 4294967295u);
}

TEST_CASE("whitespace of any kind separates words, and comments are skipped") {
  const auto r = parseKeyScript("  enter\t\tdown\r\n# a comment with type:x and \"quotes\n  up # trailing\n\nwait:5");
  REQUIRE(r.ok);
  CHECK(described(r.steps) == "enter down up wait:5");
}

TEST_CASE("an empty script or one with only comments is valid and empty") {
  CHECK(parseKeyScript("").ok);
  CHECK(parseKeyScript("").steps.empty());
  const auto r = parseKeyScript("   \n # nothing here\n");
  CHECK(r.ok);
  CHECK(r.steps.empty());
}

TEST_CASE("describeStep round-trips through the parser") {
  const char* script = R"(enter esc up down left right tab bksp wait:17 type:a type:" " type:"\"" type:"\\" type:~)";
  const auto first = parseKeyScript(script);
  REQUIRE(first.ok);
  const auto again = parseKeyScript(described(first.steps));
  REQUIRE(again.ok);
  CHECK(described(again.steps) == described(first.steps));
  REQUIRE(again.steps.size() == first.steps.size());
  for (std::size_t i = 0; i < first.steps.size(); ++i) {
    CHECK(again.steps[i].key.key == first.steps[i].key.key);
    CHECK(again.steps[i].key.ch == first.steps[i].key.ch);
    CHECK(again.steps[i].waitMs == first.steps[i].waitMs);
  }
}

TEST_CASE("malformed scripts fail with the position and the problem") {
  SUBCASE("unknown word") {
    const auto e = errorOf("enter\n  jump");
    CHECK(contains(e, "line 2, column 3"));
    CHECK(contains(e, "jump"));
  }
  SUBCASE("key names are lowercase") { CHECK(contains(errorOf("Enter"), "Enter")); }
  SUBCASE("unterminated quote") { CHECK(contains(errorOf("enter \"type:abc"), "line 1, column 7: unterminated quote")); }
  SUBCASE("unknown escape") { CHECK(contains(errorOf(R"("type:a\nb")"), "escape")); }
  SUBCASE("type: needs text") {
    CHECK(contains(errorOf("type:"), "type:"));
    CHECK(contains(errorOf("type:\"\""), "type:"));
  }
  SUBCASE("typed text must be printable ASCII") {
    CHECK(contains(errorOf("\"type:a\tb\""), "printable"));
    CHECK(contains(errorOf("type:caf\xC3\xA9"), "printable"));
  }
  SUBCASE("wait: needs a whole number that fits") {
    CHECK(contains(errorOf("wait:"), "wait:"));
    CHECK(contains(errorOf("wait:-5"), "wait:"));
    CHECK(contains(errorOf("wait:1.5"), "wait:"));
    CHECK(contains(errorOf("wait:abc"), "wait:"));
    CHECK(contains(errorOf("wait:4294967296"), "wait:"));
    CHECK(contains(errorOf("wait:99999999999999999999999"), "wait:"));
  }
  SUBCASE("a named key takes no argument") { CHECK(contains(errorOf("enter:3"), "enter:3")); }
  SUBCASE("an error after valid words discards them") {
    const auto r = parseKeyScript("enter down bogus");
    CHECK_FALSE(r.ok);
    CHECK(r.steps.empty());
    CHECK(contains(r.error, "column 12"));
  }
}

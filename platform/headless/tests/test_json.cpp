#include <doctest.h>

#include <string>

#include "json.hpp"

using tandem::headless::Json;
using tandem::headless::jsonQuote;

TEST_CASE("scalars dump as JSON literals") {
  CHECK(Json().dump() == "null");
  CHECK(Json::boolean(true).dump() == "true");
  CHECK(Json::boolean(false).dump() == "false");
  CHECK(Json::number(0).dump() == "0");
  CHECK(Json::number(-42).dump() == "-42");
  CHECK(Json::number(9007199254740993).dump() == "9007199254740993");
  CHECK(Json::string("hi").dump() == "\"hi\"");
}

TEST_CASE("objects keep insertion order and replace repeated keys") {
  Json o = Json::object();
  o.set("version", Json::number(1)).set("b", Json::boolean(true)).set("a", Json());
  o.set("b", Json::string("x"));
  CHECK(o.dump() == "{\n  \"version\": 1,\n  \"b\": \"x\",\n  \"a\": null\n}");
}

TEST_CASE("containers nest with two-space indentation, and empty ones stay on one line") {
  Json inner = Json::array();
  inner.push(Json::number(1)).push(Json::object()).push(Json::array());
  Json o = Json::object();
  o.set("list", inner);
  CHECK(o.dump() == "{\n  \"list\": [\n    1,\n    {},\n    []\n  ]\n}");
  CHECK(Json::object().dump() == "{}");
}

TEST_CASE("strings escape quotes, backslashes and control characters") {
  CHECK(jsonQuote("a\"b\\c") == R"("a\"b\\c")");
  CHECK(jsonQuote("\n\r\t\b\f") == R"("\n\r\t\b\f")");
  CHECK(jsonQuote(std::string("\x01\x1f\x7f", 3)) == R"("\u0001\u001f\u007f")");
  CHECK(jsonQuote(std::string("nul\0byte", 8)) == R"("nul\u0000byte")");
  CHECK(jsonQuote("/") == "\"/\"");
}

TEST_CASE("valid UTF-8 passes through and invalid bytes become U+FFFD") {
  CHECK(jsonQuote("caf\xC3\xA9 \xE2\x80\x94 \xF0\x9F\x8C\xB1") == "\"caf\xC3\xA9 \xE2\x80\x94 \xF0\x9F\x8C\xB1\"");
  CHECK(jsonQuote("\xFF") == R"("\ufffd")");
  CHECK(jsonQuote("a\xC3") == R"("a\ufffd")");            // truncated sequence
  CHECK(jsonQuote("\xC0\xAF") == R"("\ufffd\ufffd")");    // overlong '/'
  CHECK(jsonQuote("\xED\xA0\x80") == R"("\ufffd\ufffd\ufffd")");  // UTF-16 surrogate
  CHECK(jsonQuote("\xF4\x90\x80\x80") == R"("\ufffd\ufffd\ufffd\ufffd")");  // above U+10FFFF
  CHECK(jsonQuote("\xE2\x28\xA1") == R"("\ufffd(\ufffd")");  // bad continuation
}

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "tandem/input.hpp"

namespace tandem::host {

// A key script drives a game without a keyboard: the headless runner plays
// one, and tests use them. The syntax is a list of whitespace-separated words:
//
//   enter esc up down left right tab bksp   one named key each
//                                           ("escape" and "backspace" also work)
//   space                                   the space character
//   type:<text>                             each character of <text>, in order
//   wait:<ms>                               advance the game clock by <ms>
//                                           milliseconds (a whole number)
//   # ...                                   a comment, to the end of the line
//                                           (only where a word would start)
//
// Double quotes group a word that contains spaces, anywhere in the word:
// "type:two words" and type:"two words" are the same. Inside quotes, \" is a
// quote and \\ a backslash; no other escapes exist. Typed text must be
// printable ASCII (0x20..0x7E), the only characters a game accepts.
//
// Example: enter wait:2000 type:1 "type:fern" enter esc
struct ScriptStep {
  enum class Kind : std::uint8_t { Key, Wait };
  Kind kind = Kind::Key;
  KeyEvent key{};            // when kind == Key
  std::uint32_t waitMs = 0;  // when kind == Wait
};

struct KeyScriptResult {
  bool ok = false;
  std::vector<ScriptStep> steps;
  // Set when !ok: "line L, column C: problem".
  std::string error;
};

KeyScriptResult parseKeyScript(std::string_view text);

// A step in script syntax, for logs and reports: "enter", "type:a",
// "type:\" \"" for a typed space, "wait:250".
std::string describeStep(const ScriptStep& step);

}  // namespace tandem::host

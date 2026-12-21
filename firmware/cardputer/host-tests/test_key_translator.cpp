#include <doctest.h>

#include <set>

#include "key_translator.hpp"

using tandem::Key;
using tandem::KeyEvent;
using tandem::cardputer::KeyCodes;
using tandem::cardputer::KeyTranslator;
using tandem::cardputer::RepeatTiming;
namespace m5key = tandem::cardputer::m5key;

namespace {

// A copy of _key_value_map from M5Cardputer 1.2.0
// (src/utility/Keyboard/Keyboard.h, commit 2d4fa6646e4e5b47e0af96214b003aa7b15b8d81):
// 4 rows x 14 columns as printed on the keyboard, {base, Shift, Fn}. Function
// keys F1..F12 are 0x3A..0x45 in the Fn layer.
constexpr int kRows = 4;
constexpr int kCols = 14;
const KeyCodes kMap[kRows][kCols] = {
    {{'`', '~', m5key::kEscape}, {'1', '!', 0x3A}, {'2', '@', 0x3B}, {'3', '#', 0x3C}, {'4', '$', 0x3D},
     {'5', '%', 0x3E}, {'6', '^', 0x3F}, {'7', '&', 0x40}, {'8', '*', 0x41}, {'9', '(', 0x42},
     {'0', ')', 0x43}, {'-', '_', 0x44}, {'=', '+', 0x45},
     {m5key::kBackspace, m5key::kBackspace, m5key::kDelete}},
    {{m5key::kTab, m5key::kTab, 0}, {'q', 'Q', 0}, {'w', 'W', 0}, {'e', 'E', 0}, {'r', 'R', 0},
     {'t', 'T', 0}, {'y', 'Y', 0}, {'u', 'U', 0}, {'i', 'I', 0}, {'o', 'O', 0}, {'p', 'P', 0},
     {'[', '{', 0}, {']', '}', 0}, {'\\', '|', 0}},
    {{m5key::kFn, m5key::kFn, m5key::kFn}, {m5key::kShift, m5key::kShift, 0}, {'a', 'A', 0},
     {'s', 'S', 0}, {'d', 'D', 0}, {'f', 'F', 0}, {'g', 'G', 0}, {'h', 'H', 0}, {'j', 'J', 0},
     {'k', 'K', 0}, {'l', 'L', 0}, {';', ':', m5key::kUp}, {'\'', '"', 0},
     {m5key::kEnter, m5key::kEnter, 0}},
    {{m5key::kCtrl, m5key::kCtrl, 0}, {m5key::kOpt, m5key::kOpt, 0}, {m5key::kAlt, m5key::kAlt, 0},
     {'z', 'Z', 0}, {'x', 'X', 0}, {'c', 'C', 0}, {'v', 'V', 0}, {'b', 'B', 0}, {'n', 'N', 0},
     {'m', 'M', 0}, {',', '<', m5key::kLeft}, {'.', '>', m5key::kDown}, {'/', '?', m5key::kRight},
     {' ', ' ', 0}},
};

struct Pos {
  int row;
  int col;
};

std::uint8_t idOf(Pos p) { return static_cast<std::uint8_t>(p.row * kCols + p.col); }
KeyCodes codesOf(Pos p) { return kMap[p.row][p.col]; }

constexpr Pos kFn{2, 0};
constexpr Pos kShift{2, 1};
constexpr Pos kCtrl{3, 0};
constexpr Pos kOpt{3, 1};
constexpr Pos kAlt{3, 2};
constexpr Pos kGrave{0, 0};
constexpr Pos kOne{0, 1};
constexpr Pos kBackspace{0, 13};
constexpr Pos kTab{1, 0};
constexpr Pos kQ{1, 1};
constexpr Pos kA{2, 2};
constexpr Pos kSemicolon{2, 11};
constexpr Pos kEnter{2, 13};
constexpr Pos kComma{3, 10};
constexpr Pos kPeriod{3, 11};
constexpr Pos kSlash{3, 12};
constexpr Pos kSpace{3, 13};

std::optional<KeyEvent> press(KeyTranslator& t, Pos p, std::uint32_t now = 0) {
  return t.press(idOf(p), codesOf(p), now);
}
void release(KeyTranslator& t, Pos p) { t.release(idOf(p), codesOf(p)); }

bool isChar(const std::optional<KeyEvent>& e, char c) {
  return e && e->key == Key::Character && e->ch == c;
}
bool isNamed(const std::optional<KeyEvent>& e, Key k) { return e && e->key == k && e->ch == 0; }

}  // namespace

TEST_CASE("plain keys type their base character") {
  KeyTranslator t;
  CHECK(isChar(press(t, kA), 'a'));
  CHECK(isChar(press(t, kOne), '1'));
  CHECK(isChar(press(t, kSemicolon), ';'));
  CHECK(isChar(press(t, kSpace), ' '));
  CHECK(isChar(press(t, kGrave), '`'));
}

TEST_CASE("the bare navigation keys reach the engine as characters") {
  // The engine binds bare ` (Escape), ; . (up, down) and , / (page up,
  // down) outside text entry, and types them in text entry
  // (engine/src/keys.cpp), so the platform must pass them through as typed.
  KeyTranslator t;
  CHECK(isChar(press(t, kGrave), '`'));
  CHECK(isChar(press(t, kSemicolon), ';'));
  CHECK(isChar(press(t, kPeriod), '.'));
  CHECK(isChar(press(t, kComma), ','));
  CHECK(isChar(press(t, kSlash), '/'));
  CHECK_FALSE(t.repeat(100000));  // characters never repeat
}

TEST_CASE("Shift selects the shifted character while it is held") {
  KeyTranslator t;
  CHECK_FALSE(press(t, kShift));
  CHECK(isChar(press(t, kA), 'A'));
  CHECK(isChar(press(t, kOne), '!'));
  CHECK(isChar(press(t, kSlash), '?'));
  release(t, kShift);
  CHECK(isChar(press(t, kA), 'a'));
}

TEST_CASE("Tab, Enter and Backspace are named keys, with or without Shift") {
  KeyTranslator t;
  CHECK(isNamed(press(t, kTab), Key::Tab));
  CHECK(isNamed(press(t, kEnter), Key::Enter));
  CHECK(isNamed(press(t, kBackspace), Key::Backspace));
  press(t, kShift);
  CHECK(isNamed(press(t, kEnter), Key::Enter));
}

TEST_CASE("the Fn layer gives arrows and Escape") {
  KeyTranslator t;
  CHECK_FALSE(press(t, kFn));
  CHECK(isNamed(press(t, kSemicolon), Key::Up));
  CHECK(isNamed(press(t, kPeriod), Key::Down));
  CHECK(isNamed(press(t, kComma), Key::Left));
  CHECK(isNamed(press(t, kSlash), Key::Right));
  CHECK(isNamed(press(t, kGrave), Key::Escape));
  release(t, kFn);
  CHECK(isChar(press(t, kSemicolon), ';'));
}

TEST_CASE("Fn with a key that has no Fn meaning produces nothing") {
  KeyTranslator t;
  press(t, kFn);
  CHECK_FALSE(press(t, kA));          // no Fn layer
  CHECK_FALSE(press(t, kTab));        // no Fn layer
  CHECK_FALSE(press(t, kOne));        // F1: no tandem::Key for it
  CHECK_FALSE(press(t, kBackspace));  // Delete: no tandem::Key for it
}

TEST_CASE("Ctrl, Alt and Opt chords are reserved and type nothing") {
  for (Pos mod : {kCtrl, kAlt, kOpt}) {
    KeyTranslator t;
    CHECK_FALSE(press(t, mod));
    CHECK_FALSE(press(t, kA));
    CHECK_FALSE(press(t, kEnter));
    release(t, mod);
    CHECK(isChar(press(t, kA), 'a'));
  }
}

TEST_CASE("Fn takes precedence over Ctrl for the arrows") {
  KeyTranslator t;
  press(t, kCtrl);
  press(t, kFn);
  CHECK(isNamed(press(t, kSemicolon), Key::Up));
}

TEST_CASE("every printable ASCII character can be typed, and nothing else") {
  // Answers to prompts may contain punctuation, so the whole printable range
  // must be reachable with at most Shift.
  std::set<char> typed;
  for (int r = 0; r < kRows; ++r) {
    for (int c = 0; c < kCols; ++c) {
      for (bool shift : {false, true}) {
        KeyTranslator t;
        if (shift) press(t, kShift);
        const auto e = press(t, Pos{r, c});
        if (e && e->key == Key::Character) {
          CHECK(e->ch >= 0x20);
          CHECK(e->ch <= 0x7E);
          typed.insert(e->ch);
        }
      }
    }
  }
  CHECK(typed.size() == 95);
}

TEST_CASE("a held arrow repeats after the delay, then at the interval") {
  KeyTranslator t(RepeatTiming{400, 50});
  press(t, kFn, 0);
  CHECK(isNamed(press(t, kSemicolon, 1000), Key::Up));
  CHECK_FALSE(t.repeat(1000));
  CHECK_FALSE(t.repeat(1399));
  CHECK(isNamed(t.repeat(1400), Key::Up));
  CHECK_FALSE(t.repeat(1449));
  CHECK(isNamed(t.repeat(1450), Key::Up));
  release(t, kSemicolon);
  CHECK_FALSE(t.repeat(2000));
}

TEST_CASE("a late repeat poll yields one event, not a burst") {
  KeyTranslator t(RepeatTiming{400, 50});
  press(t, kBackspace, 0);
  CHECK(isNamed(t.repeat(5000), Key::Backspace));
  CHECK_FALSE(t.repeat(5001));
  CHECK(isNamed(t.repeat(5050), Key::Backspace));
}

TEST_CASE("characters and Enter do not repeat") {
  KeyTranslator t(RepeatTiming{400, 50});
  press(t, kA, 0);
  CHECK_FALSE(t.repeat(10000));
  press(t, kEnter, 0);
  CHECK_FALSE(t.repeat(10000));
}

TEST_CASE("changing a modifier stops the repeat") {
  KeyTranslator t(RepeatTiming{400, 50});
  press(t, kFn, 0);
  press(t, kPeriod, 0);
  release(t, kFn);  // the held key is now '.', which does not repeat
  CHECK_FALSE(t.repeat(1000));
}

TEST_CASE("releasing another key keeps the repeat going") {
  KeyTranslator t(RepeatTiming{400, 50});
  press(t, kFn, 0);
  press(t, kQ, 0);  // nothing in the Fn layer
  press(t, kPeriod, 0);
  release(t, kQ);
  CHECK(isNamed(t.repeat(400), Key::Down));
}

TEST_CASE("repeat timing survives the millisecond counter wrapping") {
  KeyTranslator t(RepeatTiming{400, 50});
  const std::uint32_t start = 0xFFFFFF00u;
  press(t, kBackspace, start);
  CHECK_FALSE(t.repeat(start + 399));
  CHECK(isNamed(t.repeat(start + 400), Key::Backspace));  // wrapped past 0
}

TEST_CASE("reset forgets held modifiers and the repeat") {
  KeyTranslator t(RepeatTiming{400, 50});
  press(t, kShift, 0);
  press(t, kBackspace, 0);
  t.reset();
  CHECK_FALSE(t.repeat(1000));
  CHECK(isChar(press(t, kA, 0), 'a'));
}

TEST_CASE("reset forgets Fn, Alt and Opt too") {
  // Any of them left held would make letters type nothing after an overflow.
  KeyTranslator t;
  press(t, kFn);
  press(t, kAlt);
  press(t, kOpt);
  t.reset();
  CHECK(isChar(press(t, kA), 'a'));
}

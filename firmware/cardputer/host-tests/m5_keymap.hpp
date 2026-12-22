#pragma once

// A copy of _key_value_map from M5Cardputer 1.2.0
// (src/utility/Keyboard/Keyboard.h, commit 2d4fa6646e4e5b47e0af96214b003aa7b15b8d81),
// the same table test_key_translator.cpp copies: 4 rows x 14 columns as
// printed, {base, Shift, Fn}. F1..F12 are 0x3A..0x45 in the Fn layer. On the
// device, keyboard.cpp reads it through Keyboard_Class::getKeyValue().
// The table's own notice, as upstream declares it (Keyboard.h's header):
// SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
// SPDX-License-Identifier: MIT

#include "key_translator.hpp"

namespace m5keymap {

using tandem::cardputer::KeyCodes;
namespace m5key = tandem::cardputer::m5key;

inline constexpr int kRows = 4;
inline constexpr int kCols = 14;

inline const KeyCodes kMap[kRows][kCols] = {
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

// x is the column (0-13), y the row (0-3), as keyboard.cpp's codesAt.
inline KeyCodes codesAt(int x, int y) { return kMap[y][x]; }

}  // namespace m5keymap

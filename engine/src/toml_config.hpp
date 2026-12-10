#pragma once

// The only way engine code includes toml++. Every engine translation unit
// that includes toml.hpp must see the same configuration, so it lives here
// and not in a build system: PlatformIO builds the engine without CMake.
//
// - TOML_HEADER_ONLY=0: toml++'s implementation is compiled once, in
//   toml_impl.cpp, instead of in every file that parses TOML. That keeps
//   rebuilds fast and guarantees one copy in the firmware image.
// - TOML_EXCEPTIONS=0: the engine is built with -fno-exceptions; parse errors
//   come back in toml::parse_result.
// - TOML_ENABLE_FORMATTERS=0: the engine only reads TOML. Dropping the
//   TOML/JSON/YAML writers saves flash on the device.
// - TOML_ENABLE_WINDOWS_COMPAT=0: no wide-string paths are needed anywhere.
// - TOML_INT_CHARCONV=1, TOML_FLOAT_CHARCONV=1: numbers are parsed with
//   <charconv> rather than stringstreams and locales. That avoids about
//   240 KB of flash on the device's GCC, and makes integer parsing the same
//   on the desktop and the device (review round 1, A3).
// - TOML_MAX_NESTED_VALUES=6: the parser recurses once per nested value, and
//   the device's stack is small (A1). toml++ v3.5 counts every level from
//   the root: each header table, each dotted-key part, an array of tables as
//   two, and each value. The format's deepest forms reach exactly 6:
//   `[[scenes.<id>.actions]]` (4) with `show_if = ["x"]` (array 5, string
//   6), and `[scenes.<id>]` (2) with `actions = [{ show_if = ["x"] }]`
//   (array 3, table 4, array 5, string 6). The spec's "arrays and inline
//   tables nested at most 4 deep" counts only arrays and inline tables;
//   this cap is the tightest one that still loads every form the format
//   has, and it also bounds dotted-key depth (a 100,000-part key is an
//   error, not a stack overflow). Tests: test_toml_hardening.cpp.

#ifndef TOML_EXCEPTIONS
#define TOML_EXCEPTIONS 0
#endif
#define TOML_HEADER_ONLY 0
#define TOML_ENABLE_FORMATTERS 0
#define TOML_ENABLE_WINDOWS_COMPAT 0
#define TOML_INT_CHARCONV 1
#define TOML_FLOAT_CHARCONV 1
#define TOML_MAX_NESTED_VALUES 6

#include <toml.hpp>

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

#ifndef TOML_EXCEPTIONS
#define TOML_EXCEPTIONS 0
#endif
#define TOML_HEADER_ONLY 0
#define TOML_ENABLE_FORMATTERS 0
#define TOML_ENABLE_WINDOWS_COMPAT 0

#include <toml.hpp>

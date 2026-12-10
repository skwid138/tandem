#pragma once

#include <string>

#include "tandem/storage.hpp"

namespace tandem::cardputer {

// Measurement only (env:cardputer-tomlprobe): parses the adventure's
// adventure.toml and role files with toml++ the way the engine's loader is
// expected to (tables, arrays, strings, integers, booleans), and reports what
// it found and the heap it used. Not built into the normal firmware.
struct TomlProbeReport {
  bool ok = false;
  std::string summary;  // one line per file, for the screen and the log
};

TomlProbeReport runTomlProbe(Storage& content, const std::string& adventureDir);

}  // namespace tandem::cardputer

#pragma once

// Test doubles shared by the engine tests.

#include <map>
#include <optional>
#include <string>

#include "tandem/storage.hpp"

namespace tandem::test {

// Storage in a map: path -> bytes.
class MemoryStorage : public Storage {
 public:
  std::optional<std::string> read(const std::string& path) override {
    ++reads;
    const auto it = files.find(path);
    if (it == files.end()) {
      return std::nullopt;
    }
    return it->second;
  }

  bool write(const std::string& path, const std::string& data) override {
    ++writes;
    files[path] = data;
    return true;
  }

  std::map<std::string, std::string> files;
  int reads = 0;
  int writes = 0;
};

// A tiny valid adventure in directory "mini": one role, "solo", with a hall,
// a prompt, an item and an ending. Tests edit copies of these strings.
inline const char* const kMiniAdventure = R"(format = 1
id = "mini"
title = "Mini"
text_speed = 0

[[roles]]
id = "solo"
name = "Solo"
description = "Plays alone."
start = "hall"
file = "solo.toml"
)";

inline const char* const kMiniRole = R"(
[items.lamp]
name = "Lamp"
description = "Bright."

[scenes.hall]
title = "Hall"
text = "A hall."

[[scenes.hall.actions]]
label = "Take the lamp"
show_if = ["!has:lamp"]
text = "You take the lamp."
give = ["lamp"]

[[scenes.hall.actions]]
label = "Open the door"
prompt = "Say the word."
answers = ["open"]
set = ["door_open"]
goto = "out"

[scenes.out]
title = "Outside"
text = "Fresh air."
ending = true
)";

inline MemoryStorage miniContent(const std::string& adventure = kMiniAdventure,
                                 const std::string& role = kMiniRole) {
  MemoryStorage s;
  s.files["mini/adventure.toml"] = adventure;
  s.files["mini/solo.toml"] = role;
  return s;
}

// Replaces the first occurrence of `from` (which must exist) with `to`.
inline std::string replaced(std::string text, const std::string& from, const std::string& to) {
  const auto pos = text.find(from);
  if (pos == std::string::npos) {
    return "<replaced: '" + from + "' not found>";
  }
  text.replace(pos, from.size(), to);
  return text;
}

}  // namespace tandem::test

#pragma once

// Test doubles shared by the engine tests.

#include <cstddef>
#include <functional>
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

// Wraps a MemoryStorage and injects the failures ADR-0004 has to survive.
// The backing storage is what "the card" holds after the fault; a test that
// simulates power loss builds a new Game or SaveSlots on the backing storage.
class FaultyStorage : public Storage {
 public:
  explicit FaultyStorage(MemoryStorage& backing) : backing_(backing) {}

  // A fault for one write call, by its 1-based number among this wrapper's
  // writes.
  struct WriteFault {
    int onWrite = -1;            // which write; -1: none
    std::size_t keepBytes = 0;   // bytes of the new data that reach the card
    bool overOld = false;        // the old file's bytes beyond keepBytes stay (in-place overwrite)
    bool reportSuccess = false;  // write() returns true anyway (a lying card)
    bool powerOff = false;       // everything fails afterwards
  };

  std::optional<std::string> read(const std::string& path) override {
    if (poweredOff) {
      return std::nullopt;
    }
    std::optional<std::string> data = backing_.read(path);
    if (readFilter) {
      data = readFilter(path, data);
    }
    return data;
  }

  bool write(const std::string& path, const std::string& data) override {
    ++writes;
    if (poweredOff || failAllWrites) {
      return false;
    }
    if (writes != fault.onWrite) {
      return backing_.write(path, data);
    }
    std::string torn = data.substr(0, fault.keepBytes);
    const auto old = backing_.files.find(path);
    if (fault.overOld && old != backing_.files.end() && old->second.size() > fault.keepBytes) {
      torn += old->second.substr(fault.keepBytes);
    }
    backing_.files[path] = torn;
    if (fault.powerOff) {
      poweredOff = true;
    }
    return fault.reportSuccess;
  }

  WriteFault fault;
  bool failAllWrites = false;
  bool poweredOff = false;
  int writes = 0;
  // Changes what a read returns (a flaky card), without changing the file.
  std::function<std::optional<std::string>(const std::string&, const std::optional<std::string>&)> readFilter;

 private:
  MemoryStorage& backing_;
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

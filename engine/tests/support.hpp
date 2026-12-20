#pragma once

// Test doubles shared by the engine tests.

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "compiling_storage.hpp"
#include "host_storage.hpp"
#include "tandem/game.hpp"
#include "tandem/input.hpp"
#include "role_source.hpp"
#include "tandem/storage.hpp"

namespace tandem::test {

inline ReadResult okRead(std::string data) {
  ReadResult r;
  r.status = ReadResult::Status::Ok;
  r.data = std::move(data);
  return r;
}

inline ReadResult statusRead(ReadResult::Status status) {
  ReadResult r;
  r.status = status;
  return r;
}

// The suite also runs with every role read from its compiled package
// (TANDEM_ROLE_SOURCE=package, test_main.cpp). A role file the compiler
// refuses leaves no package on the card, so a content error then names the
// package and says it is missing, instead of the TOML's line and problem.
inline bool readsPackages() {
#if defined(TANDEM_TEST_HOOKS)
  return detail::compiledRolesForTests();
#else
  return false;  // a test binary without the hooks (the fuzz smoke test) reads TOML
#endif
}

// The role file a content error names: "<dir>/<stem>.toml" as given, or its
// package "<dir>/<stem>.tpk" when the suite reads packages.
inline std::string roleFile(const std::string& tomlPath) {
  if (!readsPackages()) {
    return tomlPath;
  }
  return tomlPath.substr(0, tomlPath.rfind(".toml")) + ".tpk";
}

// The start of a content error about a role file that doesn't load:
// `tomlError` ("<dir>/<stem>.toml, line 1: ...") as given, or when the
// suite reads packages, "<dir>/<stem>.tpk: the package is missing".
inline std::string roleError(const std::string& tomlError) {
  if (!readsPackages()) {
    return tomlError;
  }
  return tomlError.substr(0, tomlError.find(".toml")) + ".tpk: the package is missing";
}

// The files of a map as they are, for the package compiler: no counters.
class FilesView : public Storage {
 public:
  explicit FilesView(const std::map<std::string, std::string>& files) : files_(files) {}
  ReadResult read(const std::string& path, std::size_t maxBytes) override {
    const auto it = files_.find(path);
    if (it == files_.end()) {
      return statusRead(ReadResult::Status::Missing);
    }
    if (it->second.size() > maxBytes) {
      return statusRead(ReadResult::Status::TooLarge);
    }
    return okRead(it->second);
  }
  bool write(const std::string&, const std::string&) override { return false; }

 private:
  const std::map<std::string, std::string>& files_;
};

// Storage in a map: path -> bytes. Honours the size limit like a backend
// must: an oversized file is TooLarge and nothing is returned.
//
// A role's compiled package ("<stem>.tpk") that isn't in the map is compiled
// from the TOML in the map on every read, as the compiler would have staged
// it, so every test that plays content through Game also runs against the
// compiled path (detail::setCompiledRolesForTests). A TOML that doesn't
// compile leaves no package: the read is Missing, and the compiler's message
// is in compileError.
class MemoryStorage : public Storage {
 public:
  ReadResult read(const std::string& path, std::size_t maxBytes) override {
    ++reads;
    lastMaxBytes = maxBytes;
    readPaths.push_back(path);
    const auto it = files.find(path);
    if (it == files.end()) {
      std::string package;
      if (compiled(path, package)) {
        return package.size() > maxBytes ? statusRead(ReadResult::Status::TooLarge) : okRead(std::move(package));
      }
      return statusRead(ReadResult::Status::Missing);
    }
    if (it->second.size() > maxBytes) {
      return statusRead(ReadResult::Status::TooLarge);
    }
    return okRead(it->second);
  }

  bool write(const std::string& path, const std::string& data) override {
    ++writes;
    files[path] = data;
    return true;
  }

  // The directories are the first path components below `path` of the
  // files, plus `emptyDirs` at the root. Listed in reverse order, so tests
  // prove that callers sort.
  ListResult listDirectories(const std::string& path, std::size_t maxEntries) override {
    ++lists;
    ListResult r;
    if (listStatus != ListResult::Status::Ok) {
      r.status = listStatus;
      return r;
    }
    const std::string prefix = path.empty() ? "" : path + "/";
    std::set<std::string> dirs;
    bool exists = path.empty();
    for (const auto& file : files) {
      if (file.first.rfind(prefix, 0) != 0) {
        continue;
      }
      exists = true;
      const std::size_t slash = file.first.find('/', prefix.size());
      if (slash != std::string::npos) {
        dirs.insert(file.first.substr(prefix.size(), slash - prefix.size()));
      }
    }
    if (path.empty()) {
      dirs.insert(emptyDirs.begin(), emptyDirs.end());
    }
    if (!exists) {
      r.status = ListResult::Status::Missing;
      return r;
    }
    if (dirs.size() > maxEntries) {
      r.status = ListResult::Status::TooMany;
      return r;
    }
    r.names.assign(dirs.rbegin(), dirs.rend());
    r.status = ListResult::Status::Ok;
    return r;
  }

  bool compiled(const std::string& path, std::string& package) {
    if (path.size() < 4 || path.compare(path.size() - 4, 4, ".tpk") != 0) {
      return false;
    }
    FilesView view(files);
    return host::compilePackageAt(view, path, package, compileError);
  }

  std::map<std::string, std::string> files;
  std::string compileError;
  std::set<std::string> emptyDirs;
  ListResult::Status listStatus = ListResult::Status::Ok;
  int reads = 0;
  int writes = 0;
  int lists = 0;
  std::size_t lastMaxBytes = 0;
  std::vector<std::string> readPaths;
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

  ReadResult read(const std::string& path, std::size_t maxBytes) override {
    if (poweredOff) {
      return statusRead(ReadResult::Status::Failed);
    }
    ReadResult data = backing_.read(path, maxBytes);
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
  std::function<ReadResult(const std::string&, const ReadResult&)> readFilter;

 private:
  MemoryStorage& backing_;
};

// A removable card over a MemoryStorage, as on the device: pull it out and
// put it back. Once it has been out, the old mount is stale: every read fails
// and every write is refused until refresh() remounts a card that is in.
class RemovableStorage : public Storage {
 public:
  explicit RemovableStorage(MemoryStorage& backing) : backing_(backing) {}

  ReadResult read(const std::string& path, std::size_t maxBytes) override {
    if (!inserted || !mounted) {
      return statusRead(ReadResult::Status::Failed);
    }
    return backing_.read(path, maxBytes);
  }

  bool write(const std::string& path, const std::string& data) override {
    ++writes;
    if (!inserted || !mounted || refuseWrites) {
      return false;
    }
    return backing_.write(path, data);
  }

  bool refresh() override {
    ++refreshes;
    mounted = inserted;
    return mounted;
  }

  ListResult listDirectories(const std::string& path, std::size_t maxEntries) override {
    if (!inserted || !mounted) {
      return ListResult{};  // Failed
    }
    return backing_.listDirectories(path, maxEntries);
  }

  void pull() {
    inserted = false;
    mounted = false;  // stays stale after the card is back
  }
  void insert() { inserted = true; }

  bool inserted = true;
  bool mounted = true;
  bool refuseWrites = false;  // a card that reads but won't take writes
  int refreshes = 0;
  int writes = 0;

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

// Adds the mini adventure in `dir`, with its own id and title, so a test
// can build a library of several.
inline void addAdventure(MemoryStorage& s, const std::string& dir, const std::string& id, const std::string& title) {
  s.files[dir + "/adventure.toml"] =
      replaced(replaced(kMiniAdventure, "id = \"mini\"", "id = \"" + id + "\""), "title = \"Mini\"",
               "title = \"" + title + "\"");
  s.files[dir + "/solo.toml"] = kMiniRole;
}

// content/example, copied into memory so tests can edit and fault it.
inline MemoryStorage exampleContent() {
  host::HostStorage disk(TANDEM_CONTENT_DIR);
  MemoryStorage s;
  for (const char* f : {"adventure.toml", "archivist.toml", "gardener.toml", "walkthrough.toml"}) {
    const std::string path = std::string("example/") + f;
    s.files[path] = disk.read(path, 1 << 20).data;
  }
  return s;
}

inline void press(Game& g, Key k) { g.handleKey(namedKey(k)); }
inline void type(Game& g, const std::string& text) {
  for (char c : text) {
    g.handleKey(characterKey(c));
  }
}

// Body row `row` (0-based, below the title bar) of the screen text.
inline std::string bodyRow(const Game& g, int row) {
  const std::string text = g.screenText();
  std::size_t start = 0;
  for (int i = 0; i < row + 1; ++i) {
    start = text.find('\n', start) + 1;
  }
  const std::size_t end = text.find('\n', start);
  return text.substr(start, end - start);
}

// The whole screen as one line of words, so a search doesn't depend on
// where the text wraps.
inline std::string flatText(const Game& g) {
  std::string out;
  for (char c : g.screenText()) {
    const char d = c == '\n' ? ' ' : c;
    if (d == ' ' && (out.empty() || out.back() == ' ')) {
      continue;
    }
    out.push_back(d);
  }
  return out;
}

// The menu number of an action on the actions screen, or 0.
inline int menuNumber(const Game& g, const std::string& label) {
  for (int row = 0; row < 11; ++row) {
    const std::string r = bodyRow(g, row);
    if (r.size() > 3 && r.substr(3) == label) {
      return r[0] - '0';
    }
  }
  return 0;
}

// Plays like a person: finishes reveals, clears messages, opens the actions
// and presses the action's number. Returns false if it isn't on the menu.
inline bool chooseAction(Game& g, const std::string& label) {
  g.tick(1000000);
  for (int guard = 0; guard < 10 && g.snapshot().screen == "message"; ++guard) {
    press(g, Key::Enter);
    g.tick(1000000);
  }
  if (g.snapshot().screen == "prompt") {
    press(g, Key::Escape);  // back from a prompt after a wrong answer
  }
  if (g.snapshot().screen == "scene") {
    press(g, Key::Enter);
  }
  if (g.snapshot().screen != "actions") {
    return false;
  }
  const int n = menuNumber(g, label);
  if (n < 1 || n > 9) {
    return false;
  }
  g.handleKey(characterKey(static_cast<char>('0' + n)));
  g.tick(1000000);
  return true;
}

inline void answerPrompt(Game& g, const std::string& answer) {
  type(g, answer);
  press(g, Key::Enter);
  g.tick(1000000);
}

}  // namespace tandem::test

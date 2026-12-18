#pragma once

// Reads an adventure's TOML files into the content model. Every function
// returns false on bad content and sets `error` to a message for the error
// screen: "<file>, line <n>: <where>: <problem>" (the line and the location
// when known). Nothing here throws or aborts.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "content.hpp"
#include "tandem/storage.hpp"

namespace tandem::detail {

// Why `answer` can't be typed at a prompt with `maxLength`, or "" if it can.
// Shared by the loader (accepted answers) and the walkthrough (its answers).
std::string untypeableReason(const std::string& answer, std::size_t maxLength);

// An upper estimate of the values a TOML document creates: every '=', '[',
// '{' and ',' outside strings and comments. Stops counting past `limit`.
// toml++ stops at its first syntax error, so where this lexer and TOML
// disagree on a malformed file, the parse ends there anyway.
std::size_t countTomlValues(std::string_view text, std::size_t limit);

// "<dir>/<file>", or just the file when dir is empty.
std::string contentPath(const std::string& dir, const std::string& file);

bool loadAdventure(Storage& storage, const std::string& dir, Adventure& out, std::string& error);

// Loads one role's file. Only that role's file is read: on the device the
// other role's scenes would only cost RAM.
bool loadRole(Storage& storage, const Adventure& adventure, const RoleInfo& role, RoleContent& out,
              std::string& error);

// The same with other file limits, for the host compiler of role packages
// (platform/host/package_writer.hpp): a device that plays the package never
// parses the TOML, so the package's own cap binds there instead.
struct RoleLimits {
  std::size_t maxBytes = kMaxRoleFileBytes;
  std::size_t maxValues = kMaxRoleValues;
};
bool loadRole(Storage& storage, const Adventure& adventure, const RoleInfo& role, RoleContent& out,
              std::string& error, const RoleLimits& limits);

// One walkthrough step (spec, "walkthrough.toml"): choose an action, maybe
// with an answer that must be accepted or, with `wrong`, rejected; or check
// that a label is hidden.
struct WalkthroughStep {
  bool hidden = false;  // { hidden = label }
  std::string label;    // as written; compared in display form
  bool hasAnswer = false;
  std::string answer;
  bool wrong = false;
};

struct WalkthroughSpec {
  std::vector<WalkthroughStep> steps;
  std::string endScene;
  std::vector<std::string> flags;
  std::vector<std::string> items;
};

enum class WalkthroughLoad {
  Loaded,
  Skipped,  // no walkthrough.toml, or no section for this role: not a failure
  Failed,   // `error` says why
};

// Reads one role's part of <dir>/walkthrough.toml. On Skipped, `error` says
// what was missing.
WalkthroughLoad loadWalkthrough(Storage& storage, const std::string& dir, const std::string& roleId,
                                WalkthroughSpec& out, std::string& error);

}  // namespace tandem::detail

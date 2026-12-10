#pragma once

// Reads an adventure's TOML files into the content model. Every function
// returns false on bad content and sets `error` to a message for the error
// screen: "<file>, line <n>: <where>: <problem>" (the line and the location
// when known). Nothing here throws or aborts.

#include <string>
#include <vector>

#include "content.hpp"
#include "tandem/storage.hpp"

namespace tandem::detail {

// "<dir>/<file>", or just the file when dir is empty.
std::string contentPath(const std::string& dir, const std::string& file);

bool loadAdventure(Storage& storage, const std::string& dir, Adventure& out, std::string& error);

// Loads one role's file. Only that role's file is read: on the device the
// other role's scenes would only cost RAM.
bool loadRole(Storage& storage, const Adventure& adventure, const RoleInfo& role, RoleContent& out,
              std::string& error);

struct WalkthroughStep {
  std::string choose;
  bool hasAnswer = false;
  std::string answer;
};

struct WalkthroughSpec {
  std::vector<WalkthroughStep> steps;
  std::string endScene;
  std::vector<std::string> flags;
  std::vector<std::string> items;
};

// Reads one role's part of <dir>/walkthrough.toml.
bool loadWalkthrough(Storage& storage, const std::string& dir, const std::string& roleId, WalkthroughSpec& out,
                     std::string& error);

}  // namespace tandem::detail

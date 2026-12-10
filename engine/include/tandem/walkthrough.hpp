#pragma once

#include <cstddef>
#include <string>

#include "tandem/storage.hpp"

namespace tandem {

struct WalkthroughResult {
  bool passed = false;
  // Steps executed before success or the first failure.
  std::size_t stepsRun = 0;
  // Empty on success; otherwise what failed and at which step, for humans.
  std::string message;
};

// Plays one role through `<adventureDir>/walkthrough.toml` with the engine's
// real rules (at the level of actions and answers, not key presses) and checks
// the expected end scene, flags and items. Uses no saves. See
// docs/content-format.md.
WalkthroughResult runWalkthrough(Storage& content, const std::string& adventureDir, const std::string& roleId);

}  // namespace tandem

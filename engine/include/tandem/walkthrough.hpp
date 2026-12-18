#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "tandem/storage.hpp"

namespace tandem {

struct WalkthroughResult {
  bool passed = false;
  // The walkthrough has no section for this role: nothing was run, and that
  // is not a failure (docs/content-format.md). `passed` is false.
  bool skipped = false;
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

// The same, loading the role under other file limits than the TOML path's:
// the host compiler's (platform/host/package_writer.hpp, compiledRoleLimits),
// for a role only its package plays on the device.
WalkthroughResult runWalkthrough(Storage& content, const std::string& adventureDir, const std::string& roleId,
                                 std::size_t maxRoleBytes, std::size_t maxRoleValues);

// The role ids listed in `<adventureDir>/adventure.toml`, in file order, so
// that runners never parse content themselves. Returns false and sets `error`
// if the file can't be loaded.
bool adventureRoleIds(Storage& content, const std::string& adventureDir, std::vector<std::string>& ids,
                      std::string& error);

}  // namespace tandem

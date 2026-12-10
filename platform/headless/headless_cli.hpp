#pragma once

#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace tandem::headless {

// Exit codes, following the owner's CLI convention (see --help).
enum ExitCode : int {
  kExitOk = 0,
  kExitSoftFailure = 1,  // a walkthrough failed, the game ended on its error screen, bad adventure.toml
  kExitUsage = 2,        // bad arguments, including a malformed key script
  kExitMissingDependency = 3,  // reserved by the convention; the runner has no dependencies
  kExitIo = 5,           // content root, adventure.toml or key file unreadable; screenshot not written
};

// The whole tandem-headless command line, minus the program name. Writes
// exactly one JSON object to `out` once the arguments are valid, help text to
// `out` for -h/--help, and logs and errors to `err`. Returns the exit code.
int runHeadless(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

struct RoleList {
  bool ok = false;
  std::vector<std::string> ids;  // in file order
  std::string error;             // set when !ok
};

// The role ids an adventure.toml lists, so `walkthrough` without --role can
// run every role. Only `[[roles]]` and their `id`s are read; checking the
// rest of the file is the engine's and the validator's job.
RoleList roleIdsFromAdventureToml(std::string_view text);

}  // namespace tandem::headless

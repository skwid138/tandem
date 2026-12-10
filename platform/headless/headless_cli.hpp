#pragma once

#include <ostream>
#include <string>
#include <vector>

namespace tandem::headless {

// Exit codes, following the owner's CLI convention (see --help).
enum ExitCode : int {
  kExitOk = 0,
  kExitSoftFailure = 1,  // a walkthrough failed, play ended on its error screen, the adventure can't load
  kExitUsage = 2,        // bad arguments, including a malformed key script
  kExitMissingDependency = 3,  // reserved by the convention; the runner has no dependencies
  kExitIo = 5,           // content root or key file unreadable; screenshot not written
};

// The whole tandem-headless command line, minus the program name. Writes
// exactly one JSON object to `out` once the arguments are valid, help text to
// `out` for -h/--help, and logs and errors to `err`. Returns the exit code.
int runHeadless(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

}  // namespace tandem::headless

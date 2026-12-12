#pragma once

#include <ostream>
#include <string>
#include <vector>

namespace tandem::headless {

// tandem-cues: renders every cue (CueVoice, tandem/sound.hpp) and writes it
// as <out-dir>/<cue>.wav, so the sounds can be heard and tuned without the
// simulator. The arguments exclude the program name. Prints one JSON object
// with "version": 1 on `out` once the arguments are valid, help on `out` for
// -h/--help, logs and errors on `err`. Exit codes as tandem-headless: 0, 2
// usage, 5 I/O.
int runCueAudition(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

}  // namespace tandem::headless

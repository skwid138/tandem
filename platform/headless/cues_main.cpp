// tandem-cues: writes the engine's cue sounds as WAV files, for listening.
// Run with --help.

#include <iostream>
#include <string>
#include <vector>

#include "cue_audition.hpp"

int main(int argc, char** argv) {
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  return tandem::headless::runCueAudition(args, std::cout, std::cerr);
}

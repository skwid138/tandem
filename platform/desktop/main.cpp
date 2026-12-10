// tandem-sim: the desktop simulator. See README.md in this directory, or run
// with --help.

// The simulator has an ordinary main(); SDL_SetMainReady() runs before SDL
// starts, so SDL2main is not needed on any platform.
#define SDL_MAIN_HANDLED

#include <iostream>
#include <string>
#include <vector>

#include "sim_options.hpp"
#include "simulator.hpp"

int main(int argc, char** argv) {
  using tandem::desktop::SimOptionsResult;
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  const SimOptionsResult parsed = tandem::desktop::parseSimOptions(args);
  if (parsed.status == SimOptionsResult::Status::Help) {
    std::cout << tandem::desktop::kSimHelp;
    return 0;
  }
  if (parsed.status == SimOptionsResult::Status::UsageError) {
    std::cerr << "tandem-sim: usage error: " << parsed.error << "\nRun 'tandem-sim --help' for usage.\n";
    return 2;
  }
  auto created = tandem::desktop::Simulator::create(parsed.options);
  if (!created.simulator) {
    std::cerr << "tandem-sim: error: " << created.error << "\n";
    return created.exitCode;
  }
  return created.simulator->run();
}

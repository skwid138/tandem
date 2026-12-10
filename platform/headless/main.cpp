// tandem-headless: plays walkthroughs and key scripts without a window. See
// README.md in this directory, or run with --help.

#include <iostream>
#include <string>
#include <vector>

#include "headless_cli.hpp"

int main(int argc, char** argv) {
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  return tandem::headless::runHeadless(args, std::cout, std::cerr);
}

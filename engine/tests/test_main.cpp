#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "role_source.hpp"

// TANDEM_ROLE_SOURCE=package runs the whole suite with every role read from
// its compiled package (the test doubles compile it from the TOML on every
// read), as the firmware's compiled-content build plays it; "toml", or
// unset, reads the TOML as before. CTest runs both.
int main(int argc, char** argv) {
  if (const char* s = std::getenv("TANDEM_ROLE_SOURCE")) {
    if (std::strcmp(s, "package") == 0) {
      tandem::detail::setCompiledRolesForTests(true);
    } else if (std::strcmp(s, "toml") != 0) {
      std::fprintf(stderr, "TANDEM_ROLE_SOURCE: unknown '%s' (toml or package)\n", s);
      return 2;
    }
  }
  doctest::Context context(argc, argv);
  return context.run();
}

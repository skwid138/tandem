#include <doctest.h>

#include "sd_paths.hpp"

using tandem::cardputer::joinSdPath;
using tandem::cardputer::parentDirectories;

TEST_CASE("relative paths join under the root") {
  CHECK(joinSdPath("/sd/tandem", "example/adventure.toml") == std::string("/sd/tandem/example/adventure.toml"));
  CHECK(joinSdPath("/sd/tandem", "a.toml") == std::string("/sd/tandem/a.toml"));
}

TEST_CASE("paths that could leave the root are refused") {
  CHECK_FALSE(joinSdPath("/sd/tandem", ""));
  CHECK_FALSE(joinSdPath("/sd/tandem", "/etc/passwd"));
  CHECK_FALSE(joinSdPath("/sd/tandem", ".."));
  CHECK_FALSE(joinSdPath("/sd/tandem", "../x"));
  CHECK_FALSE(joinSdPath("/sd/tandem", "a/../../x"));
  CHECK_FALSE(joinSdPath("/sd/tandem", "a/.."));
  CHECK_FALSE(joinSdPath("/sd/tandem", "a\\..\\x"));
  CHECK_FALSE(joinSdPath("/sd/tandem", "./a"));
  CHECK_FALSE(joinSdPath("/sd/tandem", "a/./b"));
}

TEST_CASE("names that merely contain dots are fine") {
  CHECK(joinSdPath("/sd/tandem", "saves/example/archivist.0.sav") ==
        std::string("/sd/tandem/saves/example/archivist.0.sav"));
  CHECK(joinSdPath("/sd/tandem", "a/..b/c..") == std::string("/sd/tandem/a/..b/c.."));
}

TEST_CASE("parent directories are listed outermost first") {
  const auto dirs = parentDirectories("/sd/tandem", "saves/example/archivist.0.sav");
  REQUIRE(dirs.size() == 2);
  CHECK(dirs[0] == "/sd/tandem/saves");
  CHECK(dirs[1] == "/sd/tandem/saves/example");
  CHECK(parentDirectories("/sd/tandem", "a.sav").empty());
}

#include <doctest.h>

#include <string>
#include <vector>

#include "sim_options.hpp"

using tandem::desktop::parseSimOptions;
using tandem::desktop::SimOptionsResult;
using Status = SimOptionsResult::Status;

namespace {
bool contains(const std::string& haystack, const std::string& needle) {
  return haystack.find(needle) != std::string::npos;
}
}  // namespace

TEST_CASE("defaults: example adventure, two role-selection views, scale 3") {
  const auto r = parseSimOptions({});
  REQUIRE(r.status == Status::Run);
  CHECK(r.options.contentRoot == "content");
  CHECK(r.options.adventure == "example");
  CHECK(r.options.savesDir == "saves");
  CHECK(r.options.screenshotsDir == "out");
  CHECK(r.options.scale == 3);
  CHECK(r.options.roles == std::vector<std::string>{"", ""});
  CHECK(r.options.frames == 0);
}

TEST_CASE("every option can be set, in either spelling") {
  const auto r = parseSimOptions({"--content", "c", "--adventure=a", "--saves", "s", "--screenshots-dir=o",
                                  "--scale", "2", "--frames=7"});
  REQUIRE(r.status == Status::Run);
  CHECK(r.options.contentRoot == "c");
  CHECK(r.options.adventure == "a");
  CHECK(r.options.savesDir == "s");
  CHECK(r.options.screenshotsDir == "o");
  CHECK(r.options.scale == 2);
  CHECK(r.options.frames == 7);
}

TEST_CASE("--role runs one view, --roles picks left and right") {
  const auto one = parseSimOptions({"--role", "gardener"});
  REQUIRE(one.status == Status::Run);
  CHECK(one.options.roles == std::vector<std::string>{"gardener"});

  const auto two = parseSimOptions({"--roles", "gardener,archivist"});
  REQUIRE(two.status == Status::Run);
  CHECK(two.options.roles == std::vector<std::string>{"gardener", "archivist"});
}

TEST_CASE("help is recognised anywhere") {
  CHECK(parseSimOptions({"-h"}).status == Status::Help);
  CHECK(parseSimOptions({"--scale", "2", "--help"}).status == Status::Help);
  CHECK(contains(tandem::desktop::kSimHelp, "Usage:"));
  CHECK(contains(tandem::desktop::kSimHelp, "Ctrl+Q"));
}

TEST_CASE("bad arguments are usage errors that say what is wrong") {
  const std::vector<std::pair<std::vector<std::string>, std::string>> cases = {
      {{"--bogus"}, "--bogus"},
      {{"stray"}, "stray"},
      {{"--content"}, "needs a value"},
      {{"--content", "--scale", "2"}, "needs a value"},
      {{"--saves="}, "non-empty"},
      {{"--scale", "0"}, "--scale"},
      {{"--scale", "9"}, "--scale"},
      {{"--scale", "two"}, "--scale"},
      {{"--scale", "-1"}, "--scale"},
      {{"--scale=-1"}, "--scale"},
      {{"--scale", "99999999999999999999"}, "--scale"},
      {{"--frames", "0"}, "--frames"},
      {{"--frames", "1.5"}, "--frames"},
      {{"--roles", "archivist"}, "exactly two"},
      {{"--roles", "a,"}, "exactly two"},
      {{"--roles", ",b"}, "exactly two"},
      {{"--roles", "a,b,c"}, "exactly two"},
      {{"--role", "a", "--roles", "a,b"}, "not both"},
  };
  for (const auto& c : cases) {
    CAPTURE(c.second);
    const auto r = parseSimOptions(c.first);
    CHECK(r.status == Status::UsageError);
    CHECK(contains(r.error, c.second));
  }
}

TEST_CASE("each view has its own saves root, like its own SD card") {
  tandem::desktop::SimOptions o;
  o.savesDir = "saves";
  CHECK(tandem::desktop::savesRootFor(o, 0) == std::filesystem::path("saves") / "p1");
  CHECK(tandem::desktop::savesRootFor(o, 1) == std::filesystem::path("saves") / "p2");
  CHECK(tandem::desktop::playerLabel(0) == "p1");
}

TEST_CASE("screenshot names are stable and a role id can't steer the path") {
  using tandem::desktop::screenshotFileName;
  CHECK(screenshotFileName("20261210-120000", 3, "p1", "archivist") == "20261210-120000-03-p1-archivist.png");
  CHECK(screenshotFileName("20261210-120000", 12, "p2", "") == "20261210-120000-12-p2-select.png");
  CHECK(screenshotFileName("s", 0, "p1", "../../etc/x y") == "s-00-p1-______etc_x_y.png");
}

TEST_CASE("--library offers every adventure; it takes no value and chooses adventure and roles on screen") {
  const auto r = parseSimOptions({"--library", "--content", "c"});
  REQUIRE(r.status == Status::Run);
  CHECK(r.options.library);
  CHECK(r.options.contentRoot == "c");
  CHECK(r.options.roles == std::vector<std::string>{"", ""});
  CHECK_FALSE(parseSimOptions({}).options.library);
  for (const auto& args : std::vector<std::vector<std::string>>{{"--library=yes"},
                                                                {"--library", "--adventure", "example"},
                                                                {"--library", "--role", "archivist"},
                                                                {"--roles", "a,b", "--library"}}) {
    const auto bad = parseSimOptions(args);
    CHECK(bad.status == Status::UsageError);
    CHECK(contains(bad.error, "--library"));
  }
}

TEST_CASE("--compiled reads roles from their packages; it takes no value") {
  CHECK_FALSE(parseSimOptions({}).options.compiled);
  const auto r = parseSimOptions({"--compiled", "--role", "archivist"});
  REQUIRE(r.status == Status::Run);
  CHECK(r.options.compiled);
  const auto bad = parseSimOptions({"--compiled=yes"});
  CHECK(bad.status == Status::UsageError);
  CHECK(contains(bad.error, "--compiled takes no value"));
}

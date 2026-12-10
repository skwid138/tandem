#include <doctest.h>

#include <string>

#include "host_storage.hpp"
#include "support.hpp"
#include "tandem/walkthrough.hpp"

using tandem::runWalkthrough;
using tandem::test::miniContent;

TEST_CASE("both roles of the reference adventure pass their walkthroughs") {
  tandem::host::HostStorage storage(TANDEM_CONTENT_DIR);
  for (const char* role : {"archivist", "gardener"}) {
    CAPTURE(role);
    const auto result = runWalkthrough(storage, "example", role);
    CHECK_MESSAGE(result.passed, result.message);
    CHECK(result.message.empty());
    CHECK(result.stepsRun == 6);
  }
}

namespace {
tandem::WalkthroughResult runMini(const std::string& walkthrough) {
  auto storage = miniContent();
  storage.files["mini/walkthrough.toml"] = walkthrough;
  return runWalkthrough(storage, "mini", "solo");
}
}  // namespace

TEST_CASE("a correct mini walkthrough passes, wrong answers included") {
  const auto r = runMini(R"(
[roles.solo]
steps = [
  { choose = "Take the lamp" },
  { choose = "Open the door", answer = "shut" },
  { choose = "Open the door", answer = " O p E n " },
]
end_scene = "out"
flags = ["door_open"]
items = ["lamp"]
)");
  CHECK_MESSAGE(r.passed, r.message);
  CHECK(r.stepsRun == 3);
}

TEST_CASE("a wrong answer changes nothing, so the end checks fail") {
  const auto r = runMini(R"(
[roles.solo]
steps = [ { choose = "Open the door", answer = "shut" } ]
end_scene = "hall"
flags = ["door_open"]
)");
  CHECK_FALSE(r.passed);
  CHECK(r.stepsRun == 1);
  CHECK(r.message == "flag 'door_open' is not set at the end");
}

TEST_CASE("walkthrough failures say what and where") {
  SUBCASE("a label that isn't visible") {
    const auto r = runMini(R"(
[roles.solo]
steps = [ { choose = "Take the lamp" }, { choose = "Take the lamp" } ]
end_scene = "hall"
)");
    CHECK_FALSE(r.passed);
    CHECK(r.stepsRun == 1);
    CHECK(r.message == "step 2 (\"Take the lamp\"): no visible action with this label in scene 'hall'");
  }
  SUBCASE("a prompt without an answer") {
    const auto r = runMini("[roles.solo]\nsteps = [ { choose = \"Open the door\" } ]\nend_scene = \"out\"\n");
    CHECK(r.message == "step 1 (\"Open the door\"): the action is a prompt and needs an answer");
    CHECK(r.stepsRun == 0);
  }
  SUBCASE("an answer for an action without a prompt") {
    const auto r =
        runMini("[roles.solo]\nsteps = [ { choose = \"Take the lamp\", answer = \"x\" } ]\nend_scene = \"hall\"\n");
    CHECK(r.message == "step 1 (\"Take the lamp\"): the action is not a prompt, so it takes no answer");
  }
  SUBCASE("the wrong end scene") {
    const auto r = runMini("[roles.solo]\nsteps = [ { choose = \"Take the lamp\" } ]\nend_scene = \"out\"\n");
    CHECK(r.message == "ended in scene 'hall', expected 'out'");
    CHECK(r.stepsRun == 1);
  }
  SUBCASE("an item not carried") {
    const auto r = runMini(
        "[roles.solo]\nsteps = [ { choose = \"Open the door\", answer = \"open\" } ]\nend_scene = \"out\"\n"
        "items = [\"lamp\"]\n");
    CHECK(r.message == "item 'lamp' is not carried at the end");
  }
  SUBCASE("no walkthrough file") {
    auto storage = miniContent();
    const auto r = runWalkthrough(storage, "mini", "solo");
    CHECK(r.message == "mini/walkthrough.toml: file not found or unreadable");
  }
  SUBCASE("an unknown role") {
    auto storage = miniContent();
    CHECK(runWalkthrough(storage, "mini", "ghost").message == "adventure.toml has no role 'ghost'");
  }
  SUBCASE("broken content") {
    auto storage = miniContent("format = 9\n");
    CHECK_FALSE(runWalkthrough(storage, "mini", "solo").passed);
  }
}

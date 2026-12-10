#include <doctest.h>

#include <string>
#include <vector>

#include "host_storage.hpp"
#include "support.hpp"
#include "tandem/walkthrough.hpp"

using tandem::adventureRoleIds;
using tandem::runWalkthrough;
using tandem::test::kMiniAdventure;
using tandem::test::kMiniRole;
using tandem::test::miniContent;
using tandem::test::replaced;

TEST_CASE("both roles of the reference adventure pass their walkthroughs, hidden and wrong steps included") {
  tandem::host::HostStorage storage(TANDEM_CONTENT_DIR);
  struct Role {
    const char* id;
    std::size_t steps;
  };
  for (const Role role : {Role{"archivist", 8}, Role{"gardener", 7}}) {
    CAPTURE(role.id);
    const auto result = runWalkthrough(storage, "example", role.id);
    CHECK_MESSAGE(result.passed, result.message);
    CHECK_FALSE(result.skipped);
    CHECK(result.message.empty());
    CHECK(result.stepsRun == role.steps);
  }
}

TEST_CASE("adventureRoleIds lists the roles in file order") {
  tandem::host::HostStorage storage(TANDEM_CONTENT_DIR);
  std::vector<std::string> ids;
  std::string error;
  REQUIRE(adventureRoleIds(storage, "example", ids, error));
  CHECK(ids == std::vector<std::string>{"archivist", "gardener"});
  auto broken = miniContent("format = 2\n");
  CHECK_FALSE(adventureRoleIds(broken, "mini", ids, error));
  CHECK(ids.empty());
  CHECK(error.find("unsupported format 2") != std::string::npos);
}

namespace {
tandem::WalkthroughResult runMini(const std::string& walkthrough, const std::string& role = kMiniRole) {
  auto storage = miniContent(kMiniAdventure, role);
  storage.files["mini/walkthrough.toml"] = walkthrough;
  return runWalkthrough(storage, "mini", "solo");
}

std::string section(const std::string& steps, const std::string& rest = "end_scene = \"out\"\n") {
  return "[roles.solo]\nsteps = [\n" + steps + "\n]\n" + rest;
}
}  // namespace

TEST_CASE("a correct mini walkthrough passes: hidden, wrong and right steps") {
  const auto r = runMini(section(R"(
  { hidden = "Fly away" },
  { choose = "Take the lamp" },
  { hidden = "Take the lamp" },
  { choose = "Open the door", answer = "shut", wrong = true },
  { choose = "Open the door", answer = " O p E n " },)",
                                 "end_scene = \"out\"\nflags = [\"door_open\"]\nitems = [\"lamp\"]\n"),
                         replaced(kMiniRole, "[scenes.out]",
                                  "[[scenes.hall.actions]]\nlabel = \"Fly away\"\nshow_if = [\"never\"]\n"
                                  "set = [\"never\"]\ngoto = \"out\"\n\n[scenes.out]"));
  CHECK_MESSAGE(r.passed, r.message);
  CHECK(r.stepsRun == 5);
}

TEST_CASE("a rejected answer fails at its own step") {
  const auto r = runMini(section(R"(
  { choose = "Open the door", answer = "shut" },
  { choose = "Open the door", answer = "open" },)"));
  CHECK_FALSE(r.passed);
  CHECK(r.stepsRun == 0);
  CHECK(r.message == "step 1 (\"Open the door\"): the answer 'shut' was rejected");
}

TEST_CASE("a wrong = true answer must be rejected") {
  const auto r = runMini(section(R"({ choose = "Open the door", answer = "OPEN", wrong = true },)"));
  CHECK(r.message == "step 1 (\"Open the door\"): the answer 'OPEN' was accepted, but the step says wrong = true");
}

TEST_CASE("hidden steps: the label must exist somewhere and not be visible here") {
  SUBCASE("visible") {
    const auto r = runMini(section(R"({ hidden = "Take the lamp" },)"));
    CHECK(r.message == "step 1 (\"Take the lamp\"): the action is visible in scene 'hall', but the step says hidden");
  }
  SUBCASE("a typo can't pass") {
    const auto r = runMini(section(R"({ hidden = "Take the lmap" },)"));
    CHECK(r.message == "step 1 (\"Take the lmap\"): no action in this role has this label");
  }
}

TEST_CASE("walkthrough answers must be typeable, wrong ones included") {
  SUBCASE("a no-break space") {
    const auto r = runMini(section("{ choose = \"Open the door\", answer = \"op\xC2\xA0" "en\" },"));
    CHECK(r.message.find("has U+00A0, which can't be typed") != std::string::npos);
  }
  SUBCASE("over max_length, spaces not counted") {
    const std::string role = replaced(kMiniRole, "answers = [\"open\"]", "answers = [\"open\"]\nmax_length = 4");
    CHECK(runMini(section(R"({ choose = "Open the door", answer = "o p e n" },)"), role).passed);
    const auto r = runMini(section(R"({ choose = "Open the door", answer = "opens", wrong = true },)"), role);
    CHECK(r.message.find("has 5 characters other than spaces; max_length is 4") != std::string::npos);
  }
  SUBCASE("longer than the 32-character input line") {
    const auto r = runMini(section(
        R"({ choose = "Open the door", answer = "o p e n o p e n o p e n o p e n o", wrong = true },)"));
    CHECK(r.message.find("is 33 characters long; the input line holds 32") != std::string::npos);
  }
}

TEST_CASE("expectations are checked against the content before playing") {
  SUBCASE("end_scene must be an ending") {
    CHECK(runMini(section("", "end_scene = \"hall\"\n")).message == "end_scene 'hall' is not an ending");
    CHECK(runMini(section("", "end_scene = \"attic\"\n")).message == "end_scene 'attic' is not a scene of this role");
  }
  SUBCASE("flags the content never sets") {
    const auto r = runMini(section("", "end_scene = \"out\"\nflags = [\"door_opne\"]\n"));
    CHECK(r.message == "flags: no action sets 'door_opne'");
    CHECK(r.stepsRun == 0);
  }
  SUBCASE("a flag only read, never set") {
    const auto r = runMini(section("", "end_scene = \"out\"\nflags = [\"lamp_lit\"]\n"),
                           replaced(kMiniRole, "show_if = [\"!has:lamp\"]", "show_if = [\"!has:lamp\", \"!lamp_lit\"]"));
    CHECK(r.message == "flags: no action sets 'lamp_lit'");
  }
  SUBCASE("items the role doesn't declare") {
    CHECK(runMini(section("", "end_scene = \"out\"\nitems = [\"torch\"]\n")).message ==
          "items: 'torch' is not an item of this role");
  }
}

TEST_CASE("a missing section or file is skipped, not failed") {
  const auto other = runMini("[roles.other]\nsteps = []\nend_scene = \"x\"\n");
  CHECK(other.skipped);
  CHECK_FALSE(other.passed);
  CHECK(other.message == "mini/walkthrough.toml: no section for role 'solo'");
  auto storage = miniContent();
  const auto none = runWalkthrough(storage, "mini", "solo");
  CHECK(none.skipped);
  CHECK(none.message == "mini/walkthrough.toml: file not found");
}

TEST_CASE("walkthrough failures say what and where") {
  SUBCASE("a label that isn't visible") {
    const auto r = runMini(section(R"({ choose = "Take the lamp" }, { choose = "Take the lamp" },)"));
    CHECK(r.stepsRun == 1);
    CHECK(r.message == "step 2 (\"Take the lamp\"): no visible action with this label in scene 'hall'");
  }
  SUBCASE("a prompt without an answer") {
    CHECK(runMini(section(R"({ choose = "Open the door" },)")).message ==
          "step 1 (\"Open the door\"): the action is a prompt and needs an answer");
  }
  SUBCASE("an answer for an action without a prompt") {
    CHECK(runMini(section(R"({ choose = "Take the lamp", answer = "x" },)")).message ==
          "step 1 (\"Take the lamp\"): the action is not a prompt, so it takes no answer");
  }
  SUBCASE("the wrong end scene") {
    const std::string role =
        std::string(kMiniRole) + "\n[scenes.cellar]\ntitle = \"Cellar\"\ntext = \"Dark.\"\nending = true\n";
    const auto r = runMini(section(R"({ choose = "Take the lamp" },)", "end_scene = \"cellar\"\n"), role);
    CHECK(r.message == "ended in scene 'hall', expected 'cellar'");
    CHECK(r.stepsRun == 1);
  }
  SUBCASE("an item not carried") {
    CHECK(runMini(section(R"({ choose = "Open the door", answer = "open" },)",
                          "end_scene = \"out\"\nitems = [\"lamp\"]\n"))
              .message == "item 'lamp' is not carried at the end");
  }
  SUBCASE("an unknown role, broken content") {
    auto storage = miniContent();
    CHECK(runWalkthrough(storage, "mini", "ghost").message == "adventure.toml has no role 'ghost'");
    auto broken = miniContent("format = 9\n");
    CHECK_FALSE(runWalkthrough(broken, "mini", "solo").passed);
    CHECK_FALSE(runWalkthrough(broken, "mini", "solo").skipped);
  }
}

TEST_CASE("walkthrough steps are checked when read") {
  struct Case {
    const char* steps;
    const char* expected;
  };
  const Case cases[] = {
      {R"({ choose = "a", hidden = "b" },)", "a step has either 'choose' or 'hidden'"},
      {R"({ answer = "x" },)", "a step has either 'choose' or 'hidden'"},
      {R"({ hidden = "a", answer = "x" },)", "a 'hidden' step takes no 'answer' or 'wrong'"},
      {R"({ choose = "a", wrong = true },)", "'wrong' needs an 'answer'"},
      {R"({ choose = "a", answer = "x", wrong = "yes" },)", "'wrong' must be true or false"},
      {R"({ chose = "a" },)", "unknown key 'chose' (did you mean 'choose'?)"},
  };
  for (const Case& c : cases) {
    CAPTURE(c.steps);
    const auto r = runMini(section(c.steps));
    CHECK_FALSE(r.passed);
    CHECK(r.message.find(c.expected) != std::string::npos);
  }
  CHECK(runMini("[roles.solo]\nsteps = []\nend_scene = \"out\"\nflag = [\"x\"]\n")
            .message.find("unknown key 'flag' (did you mean 'flags'?)") != std::string::npos);
  CHECK(runMini("[roles.solo]\nend_scene = \"out\"\n").message.find("role 'solo': missing 'steps'") !=
        std::string::npos);
  CHECK(runMini("[roles.solo]\nsteps = []\n").message.find("role 'solo': missing 'end_scene'") != std::string::npos);
}

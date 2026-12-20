// Malformed and hostile TOML never aborts, never reaches undefined behavior,
// and never overflows the stack: each becomes an error message (review
// round 1, S1/S2/A1). toml++ v3.4.0 asserted (Debug) or hit undefined
// behavior (Release) on the short inputs below and overflowed the stack on
// the long dotted keys; these tests run in every build type.

#include <doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "loader.hpp"
#include "support.hpp"
#include "tandem/game.hpp"
#include "tandem/walkthrough.hpp"

using namespace tandem;
using namespace tandem::detail;
using tandem::test::kMiniAdventure;
using tandem::test::kMiniRole;
using tandem::test::MemoryStorage;
using tandem::test::miniContent;

namespace {

// Hands over whole files whatever the limit: a backend that breaks the
// contract. The parser itself must still survive what it gets, so the long
// inputs below reach toml++ instead of stopping at the size check.
class UnlimitedStorage : public MemoryStorage {
 public:
  ReadResult read(const std::string& path, std::size_t) override { return MemoryStorage::read(path, SIZE_MAX); }
};

UnlimitedStorage unlimited(const std::string& adventure, const std::string& role = kMiniRole) {
  UnlimitedStorage s;
  s.files["mini/adventure.toml"] = adventure;
  s.files["mini/solo.toml"] = role;
  return s;
}

std::vector<std::string> hostileInputs() {
  std::vector<std::string> inputs = {"[=", "[\n", "[.", "[\xC3\xA9", "[[[", "a=[1,}", "s=[}", "[", "[[", "a=", "a=[",
                                     "a={", "a=\"", "a='''", "\"", "a.=1", "=1", "[a]\n[a]", "a=1\na=2", "\xFF\xFE",
                                     std::string("a=\"\0\"", 5)};
  std::string header = "[a";
  std::string key = "a";
  for (int i = 0; i < 100000; ++i) {
    header += ".b";
    key += ".b";
  }
  inputs.push_back(header + "]\n");
  inputs.push_back("[[" + header.substr(1) + "]]\n");
  inputs.push_back(key + " = 1\n");
  inputs.push_back("x = { " + key + " = 1 }\n");
  // The same within the 8 KB limit, so the real loading path parses them.
  inputs.push_back(header.substr(0, 8000) + "]\n");
  inputs.push_back(key.substr(0, 8000) + " = 1\n");
  inputs.push_back("a = " + std::string(1000, '[') + std::string(1000, ']') + "\n");
  inputs.push_back("a = " + std::string(1000, '{') + "\n");
  std::string inlineDeep = "a = ";
  for (int i = 0; i < 1000; ++i) {
    inlineDeep += "{b=";
  }
  inputs.push_back(inlineDeep + "1" + std::string(1000, '}') + "\n");
  return inputs;
}

}  // namespace

TEST_CASE("hostile adventure.toml inputs are errors, not crashes") {
  for (const std::string& input : hostileInputs()) {
    CAPTURE(input.substr(0, 24));
    auto storage = unlimited(input);
    Adventure adventure;
    std::string error;
    CHECK_FALSE(loadAdventure(storage, "mini", adventure, error));
    CHECK(error.rfind("mini/adventure.toml", 0) == 0);
  }
}

TEST_CASE("hostile role files and walkthroughs are errors, not crashes") {
  for (const std::string& input : hostileInputs()) {
    CAPTURE(input.substr(0, 24));
    auto storage = unlimited(kMiniAdventure, input);
    Adventure adventure;
    RoleContent role;
    std::string error;
    REQUIRE(loadAdventure(storage, "mini", adventure, error));
    CHECK_FALSE(loadRole(storage, adventure, adventure.roles[0], role, error));
    CHECK(error.rfind("mini/solo.toml", 0) == 0);

    auto walk = unlimited(kMiniAdventure);
    walk.files["mini/walkthrough.toml"] = input;
    const WalkthroughResult r = runWalkthrough(walk, "mini", "solo");
    CHECK_FALSE(r.passed);
    CHECK(r.message.rfind("mini/walkthrough.toml", 0) == 0);
  }
}

TEST_CASE("the game shows the error screen for the asserting inputs, naming the file") {
  for (const char* input : {"[=", "[\n", "[.", "[\xC3\xA9", "[[[", "a=[1,}", "s=[}"}) {
    CAPTURE(input);
    MemoryStorage content = miniContent(kMiniAdventure, input);
    MemoryStorage saves;
    Game game(content, saves, Game::Options{"mini", "solo"});
    const GameSnapshot s = game.snapshot();
    CHECK(s.screen == "error");
    CHECK(s.error.rfind(tandem::test::roleError("mini/solo.toml, line 1: not valid TOML: "), 0) == 0);
    Framebuffer frame;
    game.render(frame);
  }
}

TEST_CASE("the nesting cap admits every form of the format and nothing deeper") {
  // The deepest legal forms are in kMiniRole ([[scenes.hall.actions]] with
  // show_if) and the inline forms test in test_loader.cpp. One level more:
  const std::string tooDeep = std::string(kMiniRole) + "\n[[scenes.out.details]]\ntext = \"x\"\nshow_if = [[\"y\"]]\n";
  auto storage = miniContent(kMiniAdventure, tooDeep);
  Adventure adventure;
  RoleContent role;
  std::string error;
  REQUIRE(loadAdventure(storage, "mini", adventure, error));
  CHECK_FALSE(loadRole(storage, adventure, adventure.roles[0], role, error));
  CHECK(error.find("exceeded maximum nested value depth of 6") != std::string::npos);
  // A walkthrough's inline steps load too.
  auto walk = miniContent();
  walk.files["mini/walkthrough.toml"] =
      "[roles.solo]\nsteps = [ { choose = \"Open the door\", answer = \"open\" } ]\nend_scene = \"out\"\n";
  CHECK(runWalkthrough(walk, "mini", "solo").passed);
}

TEST_CASE("countTomlValues counts value-making tokens outside strings and comments") {
  CHECK(countTomlValues("a = 1\n", 100) == 1);
  CHECK(countTomlValues("a = [1, 2, 3]\n", 100) == 4);
  CHECK(countTomlValues("[t]\n[[u.v]]\nw = { x = 1, y = 2 }\n", 100) == 8);
  CHECK(countTomlValues("# a = [1, 2] {x=1}\n", 100) == 0);
  CHECK(countTomlValues("a = \"x = [1, {2}], y\"\n", 100) == 1);
  CHECK(countTomlValues("a = \"q\\\" = [,]\"\n", 100) == 1);    // escaped quote stays inside
  CHECK(countTomlValues("a = 'c:\\' = [\n", 100) == 3);          // no escapes in literal strings
  CHECK(countTomlValues("a = \"\"\"\nx = [1, 2]\n\"\"\"\n", 100) == 1);
  CHECK(countTomlValues("a = \"\"\"x\"\"\"\"\"\nb = 1\n", 100) == 2);  // two content quotes before the end
  CHECK(countTomlValues("a = '''\n[x]\n'''\nb = [1]\n", 100) == 3);
  CHECK(countTomlValues("a = \"\"\nb = ''\n", 100) == 2);
  CHECK(countTomlValues("a = \"unterminated\nb = [1]\n", 100) == 3);  // the line ends a broken string
  CHECK(countTomlValues(std::string(1000, ','), 10) == 11);           // stops just past the limit
}

TEST_CASE("a file with too many values is refused before parsing; text-heavy files are not") {
  std::string tiny;
  for (int i = 0; tiny.size() < 20000; ++i) {
    tiny += "k" + std::to_string(i) + "=1\n";
  }
  auto storage = miniContent(kMiniAdventure, tiny);
  Adventure adventure;
  RoleContent role;
  std::string error;
  REQUIRE(loadAdventure(storage, "mini", adventure, error));
  CHECK_FALSE(loadRole(storage, adventure, adventure.roles[0], role, error));
  CHECK(error == "mini/solo.toml: the file has more than 1536 keys, tables and values, the limit for a role file");

  // A full-size role file of ordinary prose stays far below the budget.
  std::string prose = kMiniRole;
  prose = tandem::test::replaced(prose, "text = \"A hall.\"",
                                 "text = \"\"\"\n" + std::string(20000, 'w') + ", = [ { #\n\"\"\"");
  storage = miniContent(kMiniAdventure, prose);
  CHECK(loadRole(storage, adventure, adventure.roles[0], role, error));

  CHECK(countTomlValues(tandem::test::exampleContent().files["example/archivist.toml"], 10000) < 100);
}

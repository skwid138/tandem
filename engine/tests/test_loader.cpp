#include <doctest.h>

#include <string>

#include "host_storage.hpp"
#include "loader.hpp"
#include "support.hpp"

using namespace tandem::detail;
using tandem::test::kMiniAdventure;
using tandem::test::kMiniRole;
using tandem::test::miniContent;
using tandem::test::replaced;

namespace {

// Loads the adventure and its role; returns "" on success or the error.
std::string loadError(const std::string& adventureToml, const std::string& roleToml = kMiniRole) {
  auto storage = miniContent(adventureToml, roleToml);
  Adventure adventure;
  RoleContent role;
  std::string error;
  if (!loadAdventure(storage, "mini", adventure, error)) {
    return error;
  }
  if (!loadRole(storage, adventure, adventure.roles[0], role, error)) {
    return error;
  }
  return "";
}

std::string roleError(const std::string& roleToml) { return loadError(kMiniAdventure, roleToml); }

}  // namespace

TEST_CASE("the mini adventure loads into the content model") {
  auto storage = miniContent();
  Adventure adventure;
  RoleContent role;
  std::string error;
  REQUIRE(loadAdventure(storage, "mini", adventure, error));
  CHECK(adventure.id == "mini");
  CHECK(adventure.title == "Mini");
  CHECK(adventure.textSpeed == 0);
  REQUIRE(adventure.roles.size() == 1);
  CHECK(adventure.roles[0].file == "solo.toml");
  REQUIRE(loadRole(storage, adventure, adventure.roles[0], role, error));
  REQUIRE(role.scenes.size() == 2);
  CHECK(role.scenes[role.start].id == "hall");
  const Scene& hall = role.scenes[role.start];
  REQUIRE(hall.actions.size() == 2);
  CHECK(hall.actions[1].isPrompt);
  CHECK(hall.actions[1].answers.at(0) == "OPEN");
  CHECK(hall.actions[1].maxLength == 24);
  CHECK(hall.actions[1].wrongText == "Nothing happens.");
  CHECK(role.scenes[static_cast<std::size_t>(hall.actions[1].gotoScene)].id == "out");
  CHECK(role.scenes[1].ending);
  CHECK(role.findFlag("door_open") >= 0);
}

TEST_CASE("the reference adventure in content/example loads, both roles") {
  tandem::host::HostStorage storage(TANDEM_CONTENT_DIR);
  Adventure adventure;
  std::string error;
  REQUIRE_MESSAGE(loadAdventure(storage, "example", adventure, error), error);
  CHECK(adventure.id == "example");
  REQUIRE(adventure.roles.size() == 2);
  for (const RoleInfo& info : adventure.roles) {
    RoleContent role;
    CHECK_MESSAGE(loadRole(storage, adventure, info, role, error), error);
  }
}

TEST_CASE("the derived-answer adventure in content/lighthouse loads, both roles") {
  tandem::host::HostStorage storage(TANDEM_CONTENT_DIR);
  Adventure adventure;
  std::string error;
  REQUIRE_MESSAGE(loadAdventure(storage, "lighthouse", adventure, error), error);
  CHECK(adventure.id == "lighthouse");
  REQUIRE(adventure.roles.size() == 2);
  for (const RoleInfo& info : adventure.roles) {
    RoleContent role;
    CHECK_MESSAGE(loadRole(storage, adventure, info, role, error), error);
  }
}

TEST_CASE("text_speed defaults to 60 and is capped") {
  auto storage = miniContent(replaced(kMiniAdventure, "text_speed = 0\n", ""));
  Adventure adventure;
  std::string error;
  REQUIRE(loadAdventure(storage, "mini", adventure, error));
  CHECK(adventure.textSpeed == 60);
  storage = miniContent(replaced(kMiniAdventure, "text_speed = 0", "text_speed = 99999999999"));
  REQUIRE(loadAdventure(storage, "mini", adventure, error));
  CHECK(adventure.textSpeed == kMaxTextSpeed);
}

TEST_CASE("items and scenes keep file order, not key order") {
  const std::string role = replaced(kMiniRole, "[items.lamp]", R"([items.zebra]
name = "Zebra"
description = "Striped."

[items.lamp])");
  auto storage = miniContent(kMiniAdventure, role);
  Adventure adventure;
  RoleContent content;
  std::string error;
  REQUIRE(loadAdventure(storage, "mini", adventure, error));
  REQUIRE(loadRole(storage, adventure, adventure.roles[0], content, error));
  REQUIRE(content.items.size() == 2);
  CHECK(content.items[0].id == "zebra");
  CHECK(content.items[1].id == "lamp");
}

TEST_CASE("a missing or unparsable file names the file") {
  tandem::test::MemoryStorage empty;
  Adventure adventure;
  std::string error;
  CHECK_FALSE(loadAdventure(empty, "mini", adventure, error));
  CHECK(error == "mini/adventure.toml: file not found");

  const std::string bad = loadError("format = 1\ntitle = \"x\nid = \"y\"\n");
  CHECK(bad.rfind("mini/adventure.toml, line 2: not valid TOML", 0) == 0);

  auto storage = miniContent();
  storage.files.erase("mini/solo.toml");
  REQUIRE(loadAdventure(storage, "mini", adventure, error));
  RoleContent role;
  CHECK_FALSE(loadRole(storage, adventure, adventure.roles[0], role, error));
  CHECK(error == "mini/solo.toml: file not found");
}

TEST_CASE("an unknown or missing format is refused before anything else") {
  CHECK(loadError("format = 2\n") == "mini/adventure.toml, line 1: unsupported format 2 (this engine reads format 1)");
  CHECK(loadError("id = \"x\"\n") == "mini/adventure.toml: missing 'format'");
  CHECK(loadError("format = \"1\"\n") ==
        "mini/adventure.toml, line 1: 'format' must be an integer, such as 1 (not 1.0 or \"1\")");
  CHECK(loadError("format = 1.0\n").find("'format' must be an integer") != std::string::npos);
}

TEST_CASE("files over the size limits are refused before reading, naming the limit") {
  auto storage = miniContent(std::string(kMiniAdventure) + "#" + std::string(8192, 'x') + "\n");
  Adventure adventure;
  std::string error;
  CHECK_FALSE(loadAdventure(storage, "mini", adventure, error));
  CHECK(error == "mini/adventure.toml: the file is larger than 8192 bytes, the limit for adventure.toml");
  CHECK(storage.lastMaxBytes == 8192);

  std::string role = std::string(kMiniRole) + "#";
  role += std::string(24576 - role.size(), 'x');
  CHECK(roleError(role).empty());  // exactly at the limit
  CHECK(roleError(role + "x") == "mini/solo.toml: the file is larger than 24576 bytes, the limit for a role file");

  storage = miniContent();
  storage.files["mini/walkthrough.toml"] = "#" + std::string(65536, 'x');
  WalkthroughSpec spec;
  CHECK(loadWalkthrough(storage, "mini", "solo", spec, error) == WalkthroughLoad::Failed);
  CHECK(error == "mini/walkthrough.toml: the file is larger than 65536 bytes, the limit for walkthrough.toml");
}

TEST_CASE("each required field of adventure.toml is reported by name") {
  struct Case {
    const char* line;
    const char* expected;
  };
  const Case cases[] = {
      {"id = \"mini\"\n", "missing 'id'"},
      {"title = \"Mini\"\n", "missing 'title'"},
      {"id = \"solo\"\n", "role 1: missing 'id'"},
      {"name = \"Solo\"\n", "role 'solo': missing 'name'"},
      {"description = \"Plays alone.\"\n", "role 'solo': missing 'description'"},
      {"start = \"hall\"\n", "role 'solo': missing 'start'"},
      {"file = \"solo.toml\"\n", "role 'solo': missing 'file'"},
  };
  for (const Case& c : cases) {
    CAPTURE(c.line);
    const std::string error = loadError(replaced(kMiniAdventure, c.line, ""));
    CHECK(error.find("mini/adventure.toml") == 0);
    CHECK(error.find(c.expected) != std::string::npos);
  }
  CHECK(loadError("format = 1\nid = \"mini\"\ntitle = \"Mini\"\n") == "mini/adventure.toml: missing 'roles'");
}

TEST_CASE("adventure.toml values are checked") {
  CHECK(loadError(replaced(kMiniAdventure, "id = \"mini\"", "id = \"Mini Game\"")).find("'id' 'Mini Game' must match") !=
        std::string::npos);
  CHECK(loadError(replaced(kMiniAdventure, "title = \"Mini\"", "title = 5")).find("'title' must be a string") !=
        std::string::npos);
  CHECK(loadError(replaced(kMiniAdventure, "title = \"Mini\"", "title = \"  \"")).find("'title' is empty") !=
        std::string::npos);
  CHECK(loadError(replaced(kMiniAdventure, "text_speed = 0", "text_speed = -1")).find("'text_speed' must be") !=
        std::string::npos);
  CHECK(loadError(replaced(kMiniAdventure, "file = \"solo.toml\"", "file = \"../solo.toml\""))
            .find("must be a file name next to adventure.toml") != std::string::npos);
  CHECK(loadError(replaced(kMiniAdventure, "file = \"solo.toml\"", "file = \"sub/solo.toml\""))
            .find("must be a file name next to adventure.toml") != std::string::npos);
  const std::string twice = std::string(kMiniAdventure) + R"(
[[roles]]
id = "solo"
name = "Again"
description = "A duplicate."
start = "hall"
file = "solo.toml"
)";
  CHECK(loadError(twice).find("role 'solo': another role has the same id") != std::string::npos);
}

TEST_CASE("each required field of a role file is reported by name") {
  struct Case {
    const char* from;
    const char* to;
    const char* expected;
  };
  const Case cases[] = {
      {"name = \"Lamp\"\n", "", "item 'lamp': missing 'name'"},
      {"description = \"Bright.\"\n", "", "item 'lamp': missing 'description'"},
      {"title = \"Hall\"\n", "", "scene 'hall': missing 'title'"},
      {"text = \"A hall.\"\n", "", "scene 'hall': missing 'text'"},
      {"label = \"Take the lamp\"\n", "", "scene 'hall', action 1: missing 'label'"},
      {"answers = [\"open\"]\n", "", "scene 'hall', action 2: a prompt needs 'answers'"},
  };
  for (const Case& c : cases) {
    CAPTURE(c.from);
    const std::string error = roleError(replaced(kMiniRole, c.from, c.to));
    CHECK(error.find("mini/solo.toml") == 0);
    CHECK(error.find(c.expected) != std::string::npos);
  }
  CHECK(roleError("[items.lamp]\nname = \"L\"\ndescription = \"D\"\n") == "mini/solo.toml: missing 'scenes'");
  const std::string detail = replaced(kMiniRole, "[[scenes.hall.actions]]", "[[scenes.hall.details]]\nshow_if = [\"x\"]\n\n[[scenes.hall.actions]]");
  CHECK(roleError(detail).find("scene 'hall', details 1: missing 'text'") != std::string::npos);
}

TEST_CASE("bad references in a role file are reported with their line") {
  CHECK(roleError(replaced(kMiniRole, "goto = \"out\"", "goto = \"nowhere\"")) ==
        "mini/solo.toml, line 21: scene 'hall', action 2: 'goto' 'nowhere' is not a scene in this file");
  CHECK(roleError(replaced(kMiniRole, "give = [\"lamp\"]", "give = [\"torch\"]"))
            .find("'give': there is no item 'torch' in this file") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, "give = [\"lamp\"]", "take = [\"torch\"]"))
            .find("'take': there is no item 'torch' in this file") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, "\"!has:lamp\"", "\"has:torch\""))
            .find("show_if 'has:torch': there is no item 'torch' in this file") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, "\"!has:lamp\"", "\"lamp or door\""))
            .find("is not a condition") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, "set = [\"door_open\"]", "set = [\"Door\"]"))
            .find("'set': flag 'Door' must match") != std::string::npos);
  CHECK(loadError(replaced(kMiniAdventure, "start = \"hall\"", "start = \"lobby\"")) ==
        "mini/solo.toml: role 'solo' starts in scene 'lobby' (adventure.toml), which is not in this file");
  CHECK(roleError(replaced(kMiniRole, "[scenes.out]", "[scenes.Out]")).find("scene ids must match") !=
        std::string::npos);
}

TEST_CASE("prompts are checked: answers, max_length and clue") {
  const std::string prompt = "answers = [\"open\"]";
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = []")).find("'answers' must be a non-empty array") !=
        std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"caf\xC3\xA9\"]"))
            .find("answer 'caf\xC3\xA9' has U+00E9, which can't be typed") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"NEW\xC2\xA0YORK\"]")).find("has U+00A0") !=
        std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"NEW\\tYORK\"]")).find("has U+0009") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"   \"]")).find("an answer is empty") !=
        std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"opens\"]\nmax_length = 4"))
            .find("answer 'opens' has 5 characters other than spaces; max_length is 4") != std::string::npos);
  // Spaces don't count towards max_length...
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\" o p e n \"]\nmax_length = 4")).empty());
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"NEW YORK\"]\nmax_length = 7")).empty());
  // ...but the input line holds 32 characters in all.
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"o p e n o p e n o p e n o p e n o\"]"))
            .find("is 33 characters long; the input line holds 32") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"open\"]\nmax_length = 0"))
            .find("'max_length' must be between 1 and 32") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"open\"]\nmax_length = 33"))
            .find("'max_length' must be between 1 and 32") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"open\"]\nclue = \"solo\""))
            .find("must look like \"<role>:<scene>\" or \"<role>:item:<item>\"") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"open\"]\nclue = \"solo:item:\"")).find("must look like") !=
        std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"open\"]\nclue = \"solo:thing:lamp\"")).find("must look like") !=
        std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"open\"]\nclue = \"solo:item:lamp\"")).empty());
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"open\"]\nclue = \"ghost:item:lamp\"")).find("names an unknown role") !=
        std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"open\"]\nclue = \"ghost:hall\""))
            .find("names an unknown role") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, prompt, "answers = [\"open\"]\nclue = \"solo:hall\"")).empty());
  CHECK(roleError(replaced(kMiniRole, "give = [\"lamp\"]", "give = [\"lamp\"]\nanswers = [\"x\"]"))
            .find("'answers' needs a 'prompt'") != std::string::npos);
}

// The validator's tests (tools/validate/tests/test_derived.py) use the same
// reference shapes: both sides must accept and reject the same forms and
// roles. The engine reads only one role's file, so whether another role's
// scene or item exists is the validator's check alone, as for `clue`.
TEST_CASE("derived_from references: form and role, as for clue") {
  const std::string prompt = "answers = [\"open\"]";
  const auto derived = [&](const std::string& refs) {
    return roleError(replaced(kMiniRole, prompt, prompt + "\nderived_from = " + refs));
  };
  // A repeated place is harmless: the validator warns (clue-duplicate), the
  // engine accepts it.
  for (const char* refs : {R"(["solo:hall"])", R"(["solo:item:lamp", "solo:out"])", R"(["solo:item"])",
                           R"(["solo:hall", "solo:hall"])"}) {
    CAPTURE(refs);
    CHECK(derived(refs) == "");
  }
  for (const char* bad : {"solo", "solo/hall", "solo:", ":hall", "solo:item:", "solo::hall", "solo:thing:lamp",
                          "solo:item:lamp:x", "a:b:c", "Solo:hall", "solo:Hall", ""}) {
    CAPTURE(bad);
    // Second in the list, so every entry is checked, not only the first.
    CHECK(derived(std::string(R"(["solo:hall", ")") + bad + "\"]")
              .find(std::string("'derived_from' '") + bad +
                    "' must look like \"<role>:<scene>\" or \"<role>:item:<item>\"") != std::string::npos);
  }
  CHECK(derived(R"(["solo:hall", "ghost:hall"])").find("'derived_from' 'ghost:hall' names an unknown role") !=
        std::string::npos);
  CHECK(derived(R"(["ghost:item:lamp"])").find("names an unknown role") != std::string::npos);
  for (const char* refs : {"[]", R"("solo:hall")", "[1]", R"(["solo:hall", 2])"}) {
    CAPTURE(refs);
    CHECK(derived(refs).find("'derived_from' must be a non-empty array of strings") != std::string::npos);
  }
  CHECK(derived(R"(["solo:out"])" "\nclue = \"solo:hall\"").find("use either 'clue' or 'derived_from', not both") !=
        std::string::npos);
  // Without a prompt it means nothing, like clue: the validator warns, the
  // engine ignores it.
  CHECK(roleError(replaced(kMiniRole, "give = [\"lamp\"]", "give = [\"lamp\"]\nderived_from = [\"ghost:x\"]")).empty());
  CHECK(roleError(replaced(kMiniRole, prompt, prompt + "\nderived-from = [\"solo:hall\"]"))
            .find("unknown key 'derived-from' (did you mean 'derived_from'?)") != std::string::npos);
}

TEST_CASE("an ending scene can't have actions") {
  const std::string role = std::string(kMiniRole) + "\n[[scenes.out.actions]]\nlabel = \"Back\"\ngoto = \"hall\"\n";
  CHECK(roleError(role).find("scene 'out': an ending scene can't have actions") != std::string::npos);
}

TEST_CASE("keys the format doesn't define are errors, with a hint for typos") {
  struct Case {
    std::string adventure;
    std::string role;
    const char* expected;
  };
  const Case cases[] = {
      {replaced(kMiniAdventure, "title = \"Mini\"", "title = \"Mini\"\nauthor = \"x\""), kMiniRole,
       "mini/adventure.toml, line 4: unknown key 'author'"},
      {replaced(kMiniAdventure, "start = \"hall\"", "start = \"hall\"\nstrat = \"x\""), kMiniRole,
       "role 'solo': unknown key 'strat' (did you mean 'start'?)"},
      {kMiniAdventure, replaced(kMiniRole, "show_if = [\"!has:lamp\"]", "show-if = [\"!has:lamp\"]"),
       "scene 'hall', action 1: unknown key 'show-if' (did you mean 'show_if'?)"},
      {kMiniAdventure, replaced(kMiniRole, "text = \"Fresh air.\"", "text = \"Fresh air.\"\nshow_if = [\"x\"]"),
       "scene 'out': unknown key 'show_if'"},
      {kMiniAdventure, replaced(kMiniRole, "description = \"Bright.\"", "description = \"Bright.\"\nweight = 2"),
       "item 'lamp': unknown key 'weight'"},
      {kMiniAdventure, std::string(kMiniRole) + "\n[extras]\nx = 1\n", "mini/solo.toml, line 28: unknown key 'extras'"},
  };
  for (const Case& c : cases) {
    const std::string expected = c.expected;
    const std::string actual = loadError(c.adventure, c.role);
    CAPTURE(expected);
    CAPTURE(actual);
    CHECK(actual.find(expected) != std::string::npos);
  }
  // `image` is reserved for illustrated scenes and ignored for now.
  CHECK(loadError(kMiniAdventure, replaced(kMiniRole, "text = \"Fresh air.\"",
                                           "text = \"Fresh air.\"\nimage = \"images/out.bmp\""))
            .empty());
}

TEST_CASE("display lengths over the spec's limits are errors") {
  const std::string n39(39, 'n');
  const std::string n31(31, 'n');
  CHECK(loadError(replaced(kMiniAdventure, "title = \"Mini\"", "title = \"" + n39 + "\""))
            .find("'title' is 39 characters long; the limit is 38") != std::string::npos);
  CHECK(loadError(replaced(kMiniAdventure, "name = \"Solo\"", "name = \"" + n31 + "\""))
            .find("role 'solo': 'name' is 31 characters long; the limit is 30") != std::string::npos);
  CHECK(loadError(replaced(kMiniAdventure, "description = \"Plays alone.\"",
                           "description = \"" + std::string(161, 'd') + "\""))
            .find("'description' is 161 characters long; the limit is 160") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, "name = \"Lamp\"", "name = \"" + n31 + "\""))
            .find("item 'lamp': 'name' is 31 characters long") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, "title = \"Hall\"", "title = \"" + n39 + "\""))
            .find("scene 'hall': 'title' is 39 characters long") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, "label = \"Take the lamp\"", "label = \"" + std::string(37, 'l') + "\""))
            .find("'label' is 37 characters long; the limit is 36") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, "prompt = \"Say the word.\"", "prompt = \"" + std::string(121, 'p') + "\""))
            .find("'prompt' is 121 characters long; the limit is 120") != std::string::npos);
  // Measured after the conversions: an em dash counts as two, a run of
  // spaces as one.
  CHECK(roleError(replaced(kMiniRole, "label = \"Take the lamp\"",
                           "label = \"" + std::string(35, 'l') + "\xE2\x80\x94\""))
            .find("'label' is 37 characters long") != std::string::npos);
  CHECK(roleError(replaced(kMiniRole, "label = \"Take the lamp\"", "label = \"" + std::string(30, 'l') + "        x\""))
            .empty());
}

TEST_CASE("every content form loads: inline actions and details, dotted keys") {
  const std::string role = R"(
items.lamp = { name = "Lamp", description = "Bright." }

[scenes.hall]
title = "Hall"
text = "A hall."
details = [ { show_if = ["lit", "has:lamp"], text = "Lit." } ]
actions = [
  { label = "Light", show_if = ["!lit"], set = ["lit"], give = ["lamp"] },
  { label = "Open the door", prompt = "Say it.", answers = ["open"], goto = "out" },
]

[scenes.out]
title = "Outside"
text = "Air."
ending = true
)";
  CHECK(roleError(role).empty());
}

TEST_CASE("display strings are normalized at load time") {
  const std::string role = replaced(kMiniRole, "text = \"A hall.\"", "text = \"\"\"\nA \xE2\x80\x9Cgrand\xE2\x80\x9D\nhall.\n\nIt echoes\xE2\x80\xA6\n\"\"\"");
  auto storage = miniContent(kMiniAdventure, role);
  Adventure adventure;
  RoleContent content;
  std::string error;
  REQUIRE(loadAdventure(storage, "mini", adventure, error));
  REQUIRE(loadRole(storage, adventure, adventure.roles[0], content, error));
  CHECK(content.scenes[0].text == "A \"grand\" hall.\nIt echoes...");
}

TEST_CASE("walkthrough files are read per role") {
  auto storage = miniContent();
  storage.files["mini/walkthrough.toml"] = R"(
[roles.solo]
steps = [ { choose = "Take the lamp" }, { choose = "Open the door", answer = "open" } ]
end_scene = "out"
flags = ["door_open"]
items = ["lamp"]
)";
  WalkthroughSpec spec;
  std::string error;
  REQUIRE(loadWalkthrough(storage, "mini", "solo", spec, error) == WalkthroughLoad::Loaded);
  REQUIRE(spec.steps.size() == 2);
  CHECK(spec.steps[1].hasAnswer);
  CHECK(spec.steps[1].answer == "open");
  CHECK_FALSE(spec.steps[1].wrong);
  CHECK(spec.endScene == "out");
  CHECK(loadWalkthrough(storage, "mini", "other", spec, error) == WalkthroughLoad::Skipped);
  CHECK(error == "mini/walkthrough.toml: no section for role 'other'");
  storage.files["mini/walkthrough.toml"] = "[roles.solo]\nend_scene = \"out\"\n";
  CHECK(loadWalkthrough(storage, "mini", "solo", spec, error) == WalkthroughLoad::Failed);
  CHECK(error.find("role 'solo': missing 'steps'") != std::string::npos);
  storage.files["mini/walkthrough.toml"] =
      "[roles.solo]\nend_scene = \"out\"\nsteps = [ { hidden = \"a\" }, { choose = \"b\", answer = \"c\", wrong = true } ]\n";
  REQUIRE(loadWalkthrough(storage, "mini", "solo", spec, error) == WalkthroughLoad::Loaded);
  CHECK(spec.steps[0].hidden);
  CHECK(spec.steps[0].label == "a");
  CHECK(spec.steps[1].wrong);
}

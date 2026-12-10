#include <doctest.h>

#include <string>
#include <vector>

#include "loader.hpp"
#include "rules.hpp"
#include "support.hpp"
#include "text.hpp"

using namespace tandem::detail;
using tandem::test::kMiniAdventure;
using tandem::test::miniContent;

namespace {

// A role built to exercise every rule. Action numbers in comments are the
// indices into scenes.lab.actions.
const char* const kRulesRole = R"(
[items.key]
name = "Key"
description = "A key."

[items.coin]
name = "Coin"
description = "A coin."

[scenes.hall]
title = "Hall"
text = "Start."

[[scenes.hall.details]]
show_if = ["lit"]
text = "Lit."

[[scenes.hall.actions]]   # 0: flag
label = "Needs lit"
show_if = ["lit"]

[[scenes.hall.actions]]   # 1: !flag
label = "Needs dark"
show_if = ["!lit"]

[[scenes.hall.actions]]   # 2: has:
label = "Needs key"
show_if = ["has:key"]

[[scenes.hall.actions]]   # 3: !has:
label = "Needs no key"
show_if = ["!has:key"]

[[scenes.hall.actions]]   # 4: all conditions must hold
label = "Needs lit and key"
show_if = ["lit", "has:key"]

[[scenes.hall.actions]]   # 5: clear and set the same flag: set wins
label = "Clear then set"
clear = ["lit"]
set = ["lit"]

[[scenes.hall.actions]]   # 6: take and give the same item: give wins
label = "Take then give"
take = ["key"]
give = ["key"]

[[scenes.hall.actions]]   # 7: a look action
label = "Look"
text = "Nothing special."

[[scenes.hall.actions]]   # 8: prompt
label = "Speak"
prompt = "Say it."
answers = ["open sesame", "o-k!"]
set = ["spoken"]
goto = "yard"

[[scenes.hall.actions]]   # 9: clear
label = "Darken"
clear = ["lit"]

[[scenes.hall.actions]]   # 10: take
label = "Drop key"
take = ["key"]

[scenes.yard]
title = "Yard"
text = "End."
ending = true
)";

struct Fixture {
  tandem::test::MemoryStorage storage = miniContent(kMiniAdventure, kRulesRole);
  Adventure adventure;
  RoleContent role;
  Fixture() {
    std::string error;
    REQUIRE(loadAdventure(storage, "mini", adventure, error));
    REQUIRE_MESSAGE(loadRole(storage, adventure, adventure.roles[0], role, error), error);
  }
  const Action& action(std::size_t i) const { return role.scenes[role.start].actions[i]; }
  std::uint16_t flag(const char* name) const { return static_cast<std::uint16_t>(role.findFlag(name)); }
  std::uint16_t item(const char* id) const { return static_cast<std::uint16_t>(role.findItem(id)); }
  std::vector<std::string> visibleLabels(const RoleState& s) const {
    std::vector<std::uint16_t> visible;
    visibleActions(role, s, visible);
    std::vector<std::string> labels;
    for (auto i : visible) {
      labels.push_back(role.scenes[s.scene].actions[i].label);
    }
    return labels;
  }
};

bool contains(const std::vector<std::string>& v, const std::string& s) {
  for (const auto& x : v) {
    if (x == s) {
      return true;
    }
  }
  return false;
}

}  // namespace

TEST_CASE("a fresh state starts in the start scene with nothing set or carried") {
  Fixture f;
  const RoleState s = freshState(f.role);
  CHECK(f.role.scenes[s.scene].id == "hall");
  CHECK(s.flags.size() == f.role.flags.size());
  CHECK(s.items == std::vector<std::uint8_t>{0, 0});
}

TEST_CASE("conditions: flag, !flag, has:, !has:, and all must hold") {
  Fixture f;
  RoleState s = freshState(f.role);
  auto labels = f.visibleLabels(s);
  CHECK_FALSE(contains(labels, "Needs lit"));
  CHECK(contains(labels, "Needs dark"));
  CHECK_FALSE(contains(labels, "Needs key"));
  CHECK(contains(labels, "Needs no key"));
  CHECK_FALSE(contains(labels, "Needs lit and key"));

  s.flags[f.flag("lit")] = 1;
  labels = f.visibleLabels(s);
  CHECK(contains(labels, "Needs lit"));
  CHECK_FALSE(contains(labels, "Needs dark"));
  CHECK_FALSE(contains(labels, "Needs lit and key"));

  s.items[f.item("key")] = 1;
  labels = f.visibleLabels(s);
  CHECK(contains(labels, "Needs key"));
  CHECK_FALSE(contains(labels, "Needs no key"));
  CHECK(contains(labels, "Needs lit and key"));
  // Visible actions keep file order.
  CHECK(labels.front() == "Needs lit");
}

TEST_CASE("effects apply in order clear, set, take, give") {
  Fixture f;
  RoleState s = freshState(f.role);
  CHECK(applyAction(f.action(5), s));  // clear lit, set lit: ends set
  CHECK(s.flags[f.flag("lit")] == 1);
  CHECK_FALSE(applyAction(f.action(5), s));  // already set: no change, no save due
  CHECK(applyAction(f.action(6), s));        // take key, give key: carried
  CHECK(s.items[f.item("key")] == 1);
  CHECK_FALSE(applyAction(f.action(6), s));
  CHECK(applyAction(f.action(9), s));
  CHECK(s.flags[f.flag("lit")] == 0);
  CHECK(applyAction(f.action(10), s));
  CHECK(s.items[f.item("key")] == 0);
  CHECK_FALSE(applyAction(f.action(10), s));  // taking what isn't carried changes nothing
}

TEST_CASE("a look action changes nothing; goto moves") {
  Fixture f;
  RoleState s = freshState(f.role);
  const RoleState before = s;
  CHECK_FALSE(applyAction(f.action(7), s));
  CHECK(s.scene == before.scene);
  CHECK(applyAction(f.action(8), s));
  CHECK(f.role.scenes[s.scene].id == "yard");
  CHECK(s.flags[f.flag("spoken")] == 1);
}

TEST_CASE("answers match ignoring case and whitespace; punctuation counts") {
  Fixture f;
  const Action& speak = f.action(8);
  CHECK(answerAccepted(speak, "open sesame"));
  CHECK(answerAccepted(speak, "OPENSESAME"));
  CHECK(answerAccepted(speak, "  o p e n   S e s a m e "));
  CHECK(answerAccepted(speak, "O-K!"));
  CHECK(answerAccepted(speak, "o - k !"));
  CHECK_FALSE(answerAccepted(speak, "ok"));
  CHECK_FALSE(answerAccepted(speak, "open sesame."));
  CHECK_FALSE(answerAccepted(speak, ""));
}

TEST_CASE("answer matching agrees with normalizeAnswer on every probe") {
  Fixture f;
  const Action& speak = f.action(8);
  const char* probes[] = {"", " ", "open", "OPEN SESAME", "opensesame", "open sesam", "open sesamee", "o-k!",
                          "O - K !", "ok!", "\topen\nsesame\r", "OPEN\vSESAME\f", "open_sesame", "0-k!"};
  for (const char* typed : probes) {
    CAPTURE(typed);
    const std::string n = normalizeAnswer(typed);
    const bool expected = n == speak.answers[0] || n == speak.answers[1];
    CHECK(answerAccepted(speak, typed) == expected);
  }
}

TEST_CASE("a goto to the current scene alone changes nothing") {
  Fixture f;
  RoleState s = freshState(f.role);
  Action stay;
  stay.gotoScene = s.scene;
  CHECK_FALSE(applyAction(stay, s));
}

TEST_CASE("portable state round-trips and survives content changes") {
  Fixture f;
  RoleState s = freshState(f.role);
  applyAction(f.action(5), s);
  applyAction(f.action(6), s);
  const PortableState p = toPortable(f.role, s);
  CHECK(p.scene == "hall");
  CHECK(p.flags == std::vector<std::string>{"lit"});
  CHECK(p.items == std::vector<std::string>{"key"});
  const RoleState back = fromPortable(f.role, p);
  CHECK(back.flags == s.flags);
  CHECK(back.items == s.items);
  CHECK(back.scene == s.scene);

  // From older or newer content: unknown items are dropped, unknown flags
  // kept, and a scene that's gone sends the role to its start.
  PortableState foreign;
  foreign.scene = "gone";
  foreign.flags = {"lit", "old_flag"};
  foreign.items = {"coin", "old_item"};
  const RoleState mapped = fromPortable(f.role, foreign);
  CHECK(mapped.scene == f.role.start);
  CHECK(mapped.flags[f.flag("lit")] == 1);
  CHECK(mapped.extraFlags == std::vector<std::string>{"old_flag"});
  CHECK(mapped.items[f.item("coin")] == 1);
  const PortableState again = toPortable(f.role, mapped);
  CHECK(again.flags == std::vector<std::string>{"lit", "old_flag"});
  CHECK(again.items == std::vector<std::string>{"coin"});
}

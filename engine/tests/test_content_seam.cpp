// The content seam's contract (role_source.hpp), tested behind today's TOML
// model. The model can't fail an acquire, so these tests stand in a source
// that can (detail::setRoleSourceWrapperForTests): one with a fixed number
// of scene slots that frees a scene's hold as soon as nothing holds it and
// can be told that a scene can't be read. Whatever source a compiled-content
// device uses later, Game must keep these promises with it: acquire before
// commit, a failed read changes and writes nothing, the progress stays in
// memory and Enter carries on from it, a result message keeps its source,
// and two slots suffice for every transition.

#include <doctest.h>

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "role_source.hpp"
#include "save.hpp"
#include "support.hpp"
#include "tandem/game.hpp"

using namespace tandem;
using namespace tandem::test;
using detail::RoleSource;
using detail::SceneLease;
using detail::SceneRef;

namespace {

// What the stand-in source does, set by each test before it makes a Game.
struct Flaky {
  std::uint32_t slots = 2;
  std::set<std::string> unreadable;  // scene ids whose reads fail
  bool failAll = false;              // every read fails (a pulled card)
  int acquires = 0;
  std::uint32_t maxHeld = 0;
  const RoleSource* live = nullptr;  // the source Game holds now
};
Flaky gFlaky;

// A source with `slots` scene slots in front of the source Game opened: a
// slot holds its own copy of a scene while some lease holds it, and frees
// that copy when the last one goes, as a bounded source frees or refills a
// slot. So a view used after its lease reads freed memory, which
// AddressSanitizer reports (a review found that views into the model itself
// would stay valid and hide it). In front of a compiled package (the suite
// run with TANDEM_ROLE_SOURCE=package) a slot holds a lease of the package's
// own scene instead: the same slots, counts and failures, without the copy.
class FlakySource final : public RoleSource {
 public:
  explicit FlakySource(std::unique_ptr<RoleSource> inner)
      : inner_(std::move(inner)), model_(dynamic_cast<const detail::ModelSource*>(inner_.get())),
        slots_(gFlaky.slots) {
    gFlaky.live = this;
  }
  ~FlakySource() override {
    if (gFlaky.live == this) {
      gFlaky.live = nullptr;
    }
  }

  std::size_t sceneCount() const override { return inner_->sceneCount(); }
  std::string_view sceneId(std::size_t i) const override { return inner_->sceneId(i); }
  std::size_t flagCount() const override { return inner_->flagCount(); }
  std::string_view flagName(std::size_t i) const override { return inner_->flagName(i); }
  std::size_t itemCount() const override { return inner_->itemCount(); }
  std::string_view itemId(std::size_t i) const override { return inner_->itemId(i); }
  std::string_view itemName(std::size_t i) const override { return inner_->itemName(i); }
  std::string_view itemDescription(std::size_t i) const override { return inner_->itemDescription(i); }
  std::uint16_t start() const override { return inner_->start(); }
  int findScene(std::string_view id) const override { return inner_->findScene(id); }
  int findFlag(std::string_view name) const override { return inner_->findFlag(name); }
  int findItem(std::string_view id) const override { return inner_->findItem(id); }
  std::string_view file() const override { return inner_->file(); }

 protected:
  bool hold(std::uint16_t scene, std::uint32_t& slot, SceneRef& ref, std::string& error) override {
    ++gFlaky.acquires;
    for (std::uint32_t k = 0; k < slots_.size(); ++k) {
      if (slots_[k].refs > 0 && slots_[k].scene == scene) {
        ++slots_[k].refs;  // resident already: no read
        slot = k;
        ref = slots_[k].copy ? SceneRef(*slots_[k].copy) : slots_[k].lease.ref();
        noteHeld();
        return true;
      }
    }
    if (gFlaky.failAll || gFlaky.unreadable.count(std::string(inner_->sceneId(scene))) > 0) {
      error = "the scene can't be read";
      return false;
    }
    for (std::uint32_t k = 0; k < slots_.size(); ++k) {
      if (slots_[k].refs == 0) {
        if (model_ != nullptr) {
          slots_[k].copy = std::make_unique<detail::Scene>(model_->model().scenes[scene]);
          ref = SceneRef(*slots_[k].copy);
        } else {
          if (!inner_->acquire(scene, slots_[k].lease, error)) {
            return false;
          }
          ref = slots_[k].lease.ref();
        }
        slots_[k].scene = scene;
        slots_[k].refs = 1;
        slot = k;
        noteHeld();
        return true;
      }
    }
    error = "no scene slot is free";
    return false;
  }

  void release(std::uint32_t slot) override {
    if (--slots_[slot].refs == 0) {
      slots_[slot].copy.reset();  // freed at once: a stale view reads freed memory
      slots_[slot].lease.reset();
      slots_[slot].scene = -1;
    }
  }

 private:
  void noteHeld() { gFlaky.maxHeld = std::max(gFlaky.maxHeld, held() + 1); }

  struct Slot {
    std::unique_ptr<detail::Scene> copy;
    SceneLease lease;  // in front of a compiled package
    std::int32_t scene = -1;
    std::uint16_t refs = 0;
  };
  std::unique_ptr<RoleSource> inner_;
  const detail::ModelSource* model_;  // null in front of a compiled package
  std::vector<Slot> slots_;
};

std::unique_ptr<RoleSource> wrapFlaky(std::unique_ptr<RoleSource> opened) {
  return std::make_unique<FlakySource>(std::move(opened));
}

// Puts the stand-in source in front of every role a Game opens, for one test.
struct WithFlakySource {
  explicit WithFlakySource(std::uint32_t slots = 2) {
    gFlaky = Flaky{};
    gFlaky.slots = slots;
    detail::setRoleSourceWrapperForTests(&wrapFlaky);
  }
  ~WithFlakySource() {
    detail::setRoleSourceWrapperForTests(nullptr);
    gFlaky = Flaky{};
  }
  WithFlakySource(const WithFlakySource&) = delete;
  WithFlakySource& operator=(const WithFlakySource&) = delete;
};

std::uint32_t held() { return gFlaky.live != nullptr ? gFlaky.live->held() : 0; }

const Game::Options kWalk{"walk", "walker"};

const char* const kWalkAdventure = R"(format = 1
id = "walk"
title = "Walk"
text_speed = 0

[[roles]]
id = "walker"
name = "Walker"
description = "Walks between rooms."
start = "a"
file = "walker.toml"
)";

// Moves with and without a result text, a move to the same scene, a flag
// and an ending: every way a transition can hold leases.
const char* const kWalkRole = R"(
[scenes.a]
title = "Room A"
text = "The first room, long enough to need the heap."

[[scenes.a.actions]]
label = "Walk to B"
text = "You walk to B, long enough to need the heap."
goto = "b"

[[scenes.a.actions]]
label = "Slip to B"
goto = "b"

[scenes.b]
title = "Room B"
text = "The second room, long enough to need the heap."

[[scenes.b.actions]]
label = "Back to A"
text = "You go back."
set = ["visited"]
goto = "a"

[[scenes.b.actions]]
label = "Stay in B"
text = "You stay."
goto = "b"

[[scenes.b.actions]]
label = "Finish"
text = "Done."
goto = "c"

[scenes.c]
title = "Room C"
text = "The end."
ending = true
)";

MemoryStorage walkContent() {
  MemoryStorage s;
  s.files["walk/adventure.toml"] = kWalkAdventure;
  s.files["walk/walker.toml"] = kWalkRole;
  return s;
}

bool onError(const Game& g) { return g.snapshot().screen == "error"; }

}  // namespace

TEST_CASE("seam: a destination that can't be read changes nothing and saves nothing; Enter carries on") {
  WithFlakySource flaky;
  MemoryStorage content = walkContent();
  MemoryStorage saves;
  Game g(content, saves, kWalk);
  REQUIRE(g.snapshot().sceneId == "a");
  gFlaky.unreadable = {"b"};
  REQUIRE(chooseAction(g, "Walk to B"));
  CHECK(onError(g));
  CHECK(g.snapshot().error == roleFile("walk/walker.toml") + ": the scene can't be read");
  CHECK(saves.writes == 0);  // never a save that points at a scene nobody could read
  CHECK(saves.files.empty());
  CHECK(held() == 0);  // the role and its leases went with the error

  gFlaky.failAll = true;  // now nothing can be read (a pulled card)
  press(g, Key::Enter);   // still failing: an error, one more attempt counted
  CHECK(onError(g));
  CHECK(flatText(g).find("Still failing after 1 retry.") != std::string::npos);
  CHECK(saves.writes == 0);
  gFlaky.failAll = false;
  gFlaky.unreadable.clear();
  press(g, Key::Enter);  // refresh, reload, resume from the progress kept in memory
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "a");
  REQUIRE(chooseAction(g, "Walk to B"));
  CHECK(g.snapshot().screen == "message");
  CHECK(g.snapshot().sceneId == "b");
  CHECK(saves.writes == 1);  // the move, saved once
}

TEST_CASE("seam: a failed read keeps the progress only memory holds: a flag and a move not yet saved") {
  WithFlakySource flaky;
  MemoryStorage content = walkContent();
  MemoryStorage saves;
  FaultyStorage card(saves);
  Game g(content, card, kWalk);
  REQUIRE(chooseAction(g, "Walk to B"));
  press(g, Key::Enter);
  card.failAllWrites = true;  // the next save fails: the flag lives only in memory
  REQUIRE(chooseAction(g, "Back to A"));
  press(g, Key::Enter);
  REQUIRE(g.snapshot().flags == std::vector<std::string>{"visited"});
  card.failAllWrites = false;
  gFlaky.unreadable = {"b"};
  REQUIRE(chooseAction(g, "Walk to B"));
  CHECK(onError(g));
  gFlaky.unreadable.clear();
  press(g, Key::Enter);
  CHECK(g.snapshot().sceneId == "a");
  CHECK(g.snapshot().flags == std::vector<std::string>{"visited"});  // from memory, not the card
}

TEST_CASE("seam: the message after a move keeps its source held until it closes; two slots suffice") {
  WithFlakySource flaky(2);
  MemoryStorage content = walkContent();
  MemoryStorage saves;
  Game g(content, saves, kWalk);
  REQUIRE(chooseAction(g, "Walk to B"));
  REQUIRE(g.snapshot().screen == "message");
  CHECK(g.snapshot().sceneId == "b");
  CHECK(flatText(g).find("Room A") != std::string::npos);  // the source's title
  CHECK(flatText(g).find("You walk to B, long enough") != std::string::npos);
  CHECK(held() == 2);  // the message's source, the destination being played
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(flatText(g).find("The second room, long") != std::string::npos);
  CHECK(held() == 1);
  // A move to the same scene holds one slot twice.
  REQUIRE(chooseAction(g, "Stay in B"));
  CHECK(flatText(g).find("You stay.") != std::string::npos);
  press(g, Key::Enter);
  // A move without a text releases the source at once.
  REQUIRE(chooseAction(g, "Back to A"));
  press(g, Key::Enter);
  REQUIRE(chooseAction(g, "Slip to B"));
  CHECK(g.snapshot().screen == "scene");
  CHECK(held() == 1);
  REQUIRE(chooseAction(g, "Finish"));
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "ending");
  CHECK(g.snapshot().flags == std::vector<std::string>{"visited"});
  CHECK(gFlaky.maxHeld == 2);  // never more than two at once
}

TEST_CASE("seam: one slot can't hold a source and its destination: the move is refused, nothing saved") {
  WithFlakySource flaky(1);
  MemoryStorage content = walkContent();
  MemoryStorage saves;
  Game g(content, saves, kWalk);
  REQUIRE(g.snapshot().sceneId == "a");
  REQUIRE(chooseAction(g, "Walk to B"));
  CHECK(onError(g));
  CHECK(g.snapshot().error == roleFile("walk/walker.toml") + ": no scene slot is free");
  CHECK(saves.writes == 0);
}

TEST_CASE("seam: resuming into a scene that can't be read shows the error and writes nothing; Enter resumes") {
  WithFlakySource flaky;
  MemoryStorage content = walkContent();
  MemoryStorage saves;
  {
    Game first(content, saves, kWalk);
    REQUIRE(chooseAction(first, "Walk to B"));  // saved in b
  }
  const auto saved = saves.files;
  const int writes = saves.writes;
  gFlaky.unreadable = {"b"};
  Game g(content, saves, kWalk);
  CHECK(onError(g));
  CHECK(g.snapshot().error == roleFile("walk/walker.toml") + ": the scene can't be read");
  CHECK(saves.files == saved);
  CHECK(saves.writes == writes);
  press(g, Key::Enter);
  CHECK(onError(g));
  gFlaky.unreadable.clear();
  press(g, Key::Enter);
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "b");  // from the save, not a fresh start
  CHECK(saves.writes == writes);
}

TEST_CASE("seam: a restart whose start scene can't be read writes nothing; the progress stays") {
  WithFlakySource flaky;
  MemoryStorage content = walkContent();
  MemoryStorage saves;
  Game g(content, saves, kWalk);
  REQUIRE(chooseAction(g, "Walk to B"));
  press(g, Key::Enter);
  const auto saved = saves.files;
  gFlaky.unreadable = {"a"};
  press(g, Key::Escape);
  type(g, "2");  // Restart this role
  REQUIRE(flatText(g).find("Start this role over") != std::string::npos);
  press(g, Key::Enter);
  CHECK(onError(g));
  CHECK(saves.files == saved);  // the old progress is still the card's
  gFlaky.unreadable.clear();
  press(g, Key::Enter);  // reload: carries on in b, not restarted
  CHECK(g.snapshot().sceneId == "b");
  CHECK(saves.files == saved);
}

TEST_CASE("seam: a platform restart while a move's message shows needs no third slot") {
  WithFlakySource flaky(2);
  MemoryStorage content = walkContent();
  MemoryStorage saves;
  Game g(content, saves, kWalk);
  // The message's source is the start scene: holding it again is a hit.
  REQUIRE(chooseAction(g, "Walk to B"));
  REQUIRE(g.snapshot().screen == "message");
  REQUIRE(held() == 2);  // a and b: both slots taken
  CHECK(g.resetProgress());
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "a");
  CHECK(held() == 1);
  // The source is not the start scene: only releasing it first frees a slot
  // for the start (the mutation check's CS4 survived without this case).
  REQUIRE(chooseAction(g, "Slip to B"));  // no text: b alone is held
  REQUIRE(chooseAction(g, "Finish"));     // the message from b, while c is played
  REQUIRE(g.snapshot().screen == "message");
  REQUIRE(held() == 2);  // b and c
  CHECK(g.resetProgress());
  CHECK(g.snapshot().screen == "scene");
  CHECK(g.snapshot().sceneId == "a");
  CHECK(held() == 1);
}

TEST_CASE("seam: a reload lets the role's content go before it reads anything again") {
  // Otherwise the old content and a fresh adventure.toml parse are resident
  // together; a review found nothing tested it.
  WithFlakySource flaky;
  MemoryStorage backing = walkContent();
  FaultyStorage content(backing);
  MemoryStorage saves;
  Game g(content, saves, kWalk);
  REQUIRE(chooseAction(g, "Walk to B"));
  press(g, Key::Enter);
  bool heldWhileReading = false;
  bool read = false;
  content.readFilter = [&](const std::string& path, const ReadResult& d) {
    if (path == "walk/adventure.toml") {
      read = true;
      heldWhileReading = heldWhileReading || gFlaky.live != nullptr;
    }
    return d;
  };
  g.reloadContent();
  CHECK(read);
  CHECK_FALSE(heldWhileReading);
  CHECK(g.snapshot().sceneId == "b");
}

TEST_CASE("seam: a reload (Enter or the platform's) whose scene can't be read keeps the progress in memory") {
  WithFlakySource flaky;
  MemoryStorage content = walkContent();
  MemoryStorage saves;
  FaultyStorage card(saves);
  Game g(content, card, kWalk);
  REQUIRE(chooseAction(g, "Walk to B"));
  press(g, Key::Enter);
  card.failAllWrites = true;
  REQUIRE(chooseAction(g, "Back to A"));  // a and the flag, in memory only
  press(g, Key::Enter);
  card.failAllWrites = false;
  gFlaky.unreadable = {"a"};
  g.reloadContent();
  CHECK(onError(g));
  const int writes = card.writes;
  press(g, Key::Enter);  // still unreadable
  CHECK(onError(g));
  CHECK(card.writes == writes);
  gFlaky.unreadable.clear();
  press(g, Key::Enter);
  CHECK(g.snapshot().sceneId == "a");
  CHECK(g.snapshot().flags == std::vector<std::string>{"visited"});
}

TEST_CASE("seam: a lease holds a scene until reset or moved from; then it holds no view") {
  detail::RoleContent model;
  model.scenes.resize(2);
  model.scenes[0].id = "a";
  model.scenes[0].title = "A";
  model.scenes[1].id = "b";
  detail::ModelSource source(model);
  SceneLease one;
  std::string error;
  REQUIRE(source.acquire(0, one, error));
  CHECK(one.held());
  CHECK(one.ref().title() == "A");
  CHECK(source.held() == 1);
  SceneLease two = std::move(one);
  CHECK_FALSE(one.held());  // NOLINT: moved from, on purpose
  CHECK(two.held());
  CHECK(source.held() == 1);
  CHECK_FALSE(source.acquire(2, two, error));  // out of range: what `two` held is kept
  CHECK(error == "scene 2 is out of range");
  CHECK(two.held());
  CHECK(two.scene() == 0);
  REQUIRE(source.acquire(1, two, error));  // replaces its hold
  CHECK(source.held() == 1);
  CHECK(two.scene() == 1);
  two.reset();
  CHECK_FALSE(two.held());
  CHECK(two.scene() == 0);  // and no view of it: a stale use reads a null scene
  CHECK(source.held() == 0);
}

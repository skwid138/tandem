#include "source_comparison.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "content.hpp"
#include "loader.hpp"
#include "package_writer.hpp"
#include "rules.hpp"
#include "tandem/game.hpp"
#include "tandem/input.hpp"
#include "text.hpp"

namespace tandem::host {

namespace {

using namespace detail;

// Saves in memory, so both Games' files can be compared and copied.
class MapStorage final : public Storage {
 public:
  ReadResult read(const std::string& path, std::size_t maxBytes) override {
    ReadResult r;
    const auto it = files.find(path);
    if (it == files.end()) {
      r.status = ReadResult::Status::Missing;
    } else if (it->second.size() > maxBytes) {
      r.status = ReadResult::Status::TooLarge;
    } else {
      r.status = ReadResult::Status::Ok;
      r.data = it->second;
    }
    return r;
  }
  bool write(const std::string& path, const std::string& data) override {
    ++writes;
    files[path] = data;
    return true;
  }

  std::map<std::string, std::string> files;
  int writes = 0;
};

// Long enough for any reveal or timed screen to finish.
constexpr std::uint32_t kSettleMs = 1000000;

Game::Options optionsFor(const std::string& dir, const std::string& roleId, bool packages) {
  Game::Options o{dir, roleId};
  o.compiledRoles = packages;
  return o;
}

// The first difference between two Games after the same inputs, or "".
std::string difference(Game& a, Game& b) {
  const GameSnapshot x = a.snapshot();
  const GameSnapshot y = b.snapshot();
  if (x.screen != y.screen) {
    return "the TOML shows screen '" + x.screen + "', the package '" + y.screen + "'";
  }
  if (x.sceneId != y.sceneId) {
    return "the TOML is in scene '" + x.sceneId + "', the package in '" + y.sceneId + "'";
  }
  if (x.flags != y.flags) {
    return "the flags differ";
  }
  if (x.items != y.items) {
    return "the items differ";
  }
  if (a.screenText() != b.screenText()) {
    return "the screen text differs";
  }
  return "";
}

std::string errorOf(Game& g) {
  const GameSnapshot s = g.snapshot();
  return s.screen == "error" ? ": " + s.error : " (screen '" + s.screen + "')";
}

// The two Games, given the same keys in lockstep and compared on every
// screen they pass through: scenes, actions, messages, prompts. Without a
// TOML Game (a role over the TOML path's limits) the package Game alone.
class Pair {
 public:
  Pair(Game* toml, Game& package) : toml_(toml), package_(package) {}

  void press(Key k) {
    if (toml_ != nullptr) {
      toml_->handleKey(namedKey(k));
    }
    package_.handleKey(namedKey(k));
  }
  void type(char c) {
    if (toml_ != nullptr) {
      toml_->handleKey(characterKey(c));
    }
    package_.handleKey(characterKey(c));
  }
  void tick() {
    if (toml_ != nullptr) {
      toml_->tick(kSettleMs);
    }
    package_.tick(kSettleMs);
  }
  std::string screen() { return package_.snapshot().screen; }

  // "" while both show the same; else the first difference, kept.
  const std::string& compare() {
    if (why_.empty() && toml_ != nullptr) {
      why_ = difference(*toml_, package_);
    }
    return why_;
  }

  // Finishes reveals and reads on through messages, comparing each.
  void settle() {
    tick();
    for (int guard = 0; guard < 64 && compare().empty() && screen() == "message"; ++guard) {
      press(Key::Enter);
      tick();
    }
    compare();
  }

  // Opens the actions and chooses the visible action at `position` of
  // `count` by moving to it: no label is read from the screen.
  bool choose(std::size_t position, std::size_t count) {
    settle();
    if (screen() == "prompt") {
      press(Key::Escape);  // back from a prompt after a wrong answer
      tick();
    }
    if (screen() == "scene") {
      compare();
      press(Key::Enter);
      tick();
    }
    if (!compare().empty() || screen() != "actions") {
      return false;
    }
    for (std::size_t k = 0; k < count; ++k) {
      press(Key::Up);
    }
    for (std::size_t k = 0; k < position; ++k) {
      press(Key::Down);
    }
    press(Key::Enter);
    tick();
    return compare().empty();
  }

  void answer(const std::string& text) {
    compare();  // the prompt
    for (char c : text) {
      type(c);
    }
    press(Key::Enter);
    tick();
    compare();
  }

 private:
  Game* toml_;
  Game& package_;
  std::string why_;
};

// "" when `g` is where the rules are, with the same flags and items; else
// what differs, `who` naming the Game.
std::string againstRules(Game& g, const RoleContent& role, const RoleState& state, const std::string& who) {
  const GameSnapshot s = g.snapshot();
  const PortableState rules = toPortable(role, state);
  if (s.sceneId != rules.scene) {
    return who + " is in scene '" + s.sceneId + "', the rules in '" + rules.scene + "'";
  }
  if (s.flags != rules.flags) {
    return who + "'s flags aren't the rules'";
  }
  if (s.items != rules.items) {
    return who + "'s items aren't the rules'";
  }
  return "";
}

}  // namespace

SourceComparison compareSources(Storage& toml, Storage& packages, const std::string& dir, const std::string& roleId) {
  SourceComparison result;
  Adventure adventure;
  RoleContent role;
  WalkthroughSpec spec;
  std::string error;
  if (!loadAdventure(toml, dir, adventure, error)) {
    result.message = error;
    return result;
  }
  const int roleIndex = adventure.findRole(roleId);
  if (roleIndex < 0) {
    result.message = "adventure.toml has no role '" + roleId + "'";
    return result;
  }
  // The compiler's limits: a role may be larger than the TOML path takes on
  // the device, and then only its package plays. Its package is then played
  // against the rules alone, with no TOML Game to compare it with.
  const RoleInfo& info = adventure.roles[static_cast<std::size_t>(roleIndex)];
  if (!loadRole(toml, adventure, info, role, error, compiledRoleLimits())) {
    result.message = error;
    return result;
  }
  {
    RoleContent check;
    std::string why;
    result.packageOnly = !loadRole(toml, adventure, info, check, why);
  }
  switch (loadWalkthrough(toml, dir, roleId, spec, error)) {
    case WalkthroughLoad::Loaded:
      break;
    case WalkthroughLoad::Skipped:
      result.skipped = true;
      result.message = error;
      return result;
    case WalkthroughLoad::Failed:
      result.message = error;
      return result;
  }

  MapStorage tomlSaves;
  MapStorage packageSaves;
  std::unique_ptr<Game> fromToml;
  if (!result.packageOnly) {
    fromToml = std::make_unique<Game>(toml, tomlSaves, optionsFor(dir, roleId, false));
  }
  Game fromPackage(packages, packageSaves, optionsFor(dir, roleId, true));
  Pair both(fromToml.get(), fromPackage);
  both.tick();
  if (fromToml && fromToml->snapshot().screen != "scene") {
    result.message = "the TOML doesn't start" + errorOf(*fromToml);
    return result;
  }
  if (fromPackage.snapshot().screen != "scene") {
    result.message = "the package doesn't start" + errorOf(fromPackage);
    return result;
  }

  RoleState state = freshState(role);
  std::vector<std::uint16_t> visible;
  for (std::size_t i = 0; i < spec.steps.size(); ++i) {
    const WalkthroughStep& step = spec.steps[i];
    const std::string where = "step " + std::to_string(i + 1) + " (\"" + step.label + "\"): ";
    const Scene& scene = role.scenes[state.scene];
    const std::string label = normalizeLine(step.label);
    visibleActions(role, state, visible);
    std::size_t position = visible.size();
    for (std::size_t k = 0; k < visible.size(); ++k) {
      if (scene.actions[visible[k]].label == label) {
        position = k;
        break;
      }
    }
    if (step.hidden) {
      // The engine's walkthrough runner checks the lock; nothing to press.
      result.stepsRun = i + 1;
      continue;
    }
    if (position == visible.size()) {
      result.message = where + "no visible action with this label in scene '" + scene.id +
                       "' (run the walkthrough command for the TOML's own check)";
      return result;
    }
    const Action& action = scene.actions[visible[position]];
    if (!both.choose(position, visible.size())) {
      result.message = where + (both.compare().empty() ? "the Games show no actions" + errorOf(fromPackage)
                                                       : both.compare());
      return result;
    }
    if (action.isPrompt) {
      both.answer(step.answer);
    }
    if (!action.isPrompt || (!step.wrong && answerAccepted(action, step.answer))) {
      applyAction(action, state);
    }
    both.settle();
    std::string why = both.compare();
    if (why.empty()) {
      why = againstRules(fromPackage, role, state, "the package");
    }
    if (why.empty() && fromToml && tomlSaves.files != packageSaves.files) {
      why = "the save files differ";
    }
    if (!why.empty()) {
      result.message = where + why;
      return result;
    }
    ++result.savesCompared;
    result.stepsRun = i + 1;

    if (i % 7 == 6 || i + 1 == spec.steps.size()) {
      // The TOML Game's saves, resumed by a fresh Game of each kind; with
      // no TOML Game, the package's own.
      const std::map<std::string, std::string>& saved = fromToml ? tomlSaves.files : packageSaves.files;
      MapStorage a;
      a.files = saved;
      MapStorage b;
      b.files = saved;
      std::unique_ptr<Game> resumedToml;
      if (fromToml) {
        resumedToml = std::make_unique<Game>(toml, a, optionsFor(dir, roleId, false));
      }
      Game resumedPackage(packages, b, optionsFor(dir, roleId, true));
      Pair resumed(resumedToml.get(), resumedPackage);
      resumed.settle();
      why = resumed.compare();
      if (why.empty()) {
        why = againstRules(resumedPackage, role, state, "the resumed package");
      }
      if (why.empty() && (a.writes != 0 || b.writes != 0)) {
        why = "resuming wrote a save";
      }
      if (!why.empty()) {
        result.message = where + "resumed: " + why;
        return result;
      }
      ++result.resumesCompared;
    }
  }

  const GameSnapshot end = fromPackage.snapshot();
  if (end.screen != "ending" || end.sceneId != spec.endScene) {
    result.message = "the package ended in scene '" + end.sceneId + "' on screen '" + end.screen + "', expected '" +
                     spec.endScene + "'";
    return result;
  }
  for (const std::string& flag : spec.flags) {
    if (std::find(end.flags.begin(), end.flags.end(), flag) == end.flags.end()) {
      result.message = "flag '" + flag + "' is not set at the end";
      return result;
    }
  }
  for (const std::string& item : spec.items) {
    if (std::find(end.items.begin(), end.items.end(), item) == end.items.end()) {
      result.message = "item '" + item + "' is not carried at the end";
      return result;
    }
  }
  result.passed = true;
  return result;
}

}  // namespace tandem::host

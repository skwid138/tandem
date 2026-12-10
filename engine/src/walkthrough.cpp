// Plays walkthrough.toml through the real rules (rules.hpp), at the level of
// actions and answers. It never touches saves or screens.

#include "tandem/walkthrough.hpp"

#include <cstdint>
#include <vector>

#include "content.hpp"
#include "loader.hpp"
#include "rules.hpp"
#include "text.hpp"

namespace tandem {

using namespace detail;

WalkthroughResult runWalkthrough(Storage& content, const std::string& adventureDir, const std::string& roleId) {
  WalkthroughResult result;
  Adventure adventure;
  RoleContent role;
  WalkthroughSpec spec;
  std::string error;
  if (!loadAdventure(content, adventureDir, adventure, error)) {
    result.message = error;
    return result;
  }
  const int roleIndex = adventure.findRole(roleId);
  if (roleIndex < 0) {
    result.message = "adventure.toml has no role '" + roleId + "'";
    return result;
  }
  if (!loadRole(content, adventure, adventure.roles[static_cast<std::size_t>(roleIndex)], role, error) ||
      !loadWalkthrough(content, adventureDir, roleId, spec, error)) {
    result.message = error;
    return result;
  }

  RoleState state = freshState(role);
  std::vector<std::uint16_t> visible;
  for (std::size_t i = 0; i < spec.steps.size(); ++i) {
    const WalkthroughStep& step = spec.steps[i];
    const std::string where = "step " + std::to_string(i + 1) + " (\"" + step.choose + "\"): ";
    const Scene& scene = role.scenes[state.scene];
    // Labels are compared in display form, so a typographic quote in the
    // content matches the same quote in the walkthrough.
    const std::string label = normalizeLine(step.choose);
    visibleActions(role, state, visible);
    const Action* chosen = nullptr;
    for (std::uint16_t a : visible) {
      if (scene.actions[a].label == label) {
        chosen = &scene.actions[a];
        break;
      }
    }
    if (chosen == nullptr) {
      result.message = where + "no visible action with this label in scene '" + scene.id + "'";
      return result;
    }
    if (chosen->isPrompt && !step.hasAnswer) {
      result.message = where + "the action is a prompt and needs an answer";
      return result;
    }
    if (!chosen->isPrompt && step.hasAnswer) {
      result.message = where + "the action is not a prompt, so it takes no answer";
      return result;
    }
    // A wrong answer changes nothing, exactly as in the game.
    if (!chosen->isPrompt || answerAccepted(*chosen, step.answer)) {
      applyAction(*chosen, state);
    }
    result.stepsRun = i + 1;
  }

  const std::string& endScene = role.scenes[state.scene].id;
  if (endScene != spec.endScene) {
    result.message = "ended in scene '" + endScene + "', expected '" + spec.endScene + "'";
    return result;
  }
  for (const std::string& flag : spec.flags) {
    const int f = role.findFlag(flag);
    if (f < 0 || state.flags[static_cast<std::size_t>(f)] == 0) {
      result.message = "flag '" + flag + "' is not set at the end";
      return result;
    }
  }
  for (const std::string& id : spec.items) {
    const int item = role.findItem(id);
    if (item < 0 || state.items[static_cast<std::size_t>(item)] == 0) {
      result.message = "item '" + id + "' is not carried at the end";
      return result;
    }
  }
  result.passed = true;
  return result;
}

}  // namespace tandem

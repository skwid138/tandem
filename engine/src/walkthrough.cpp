// Plays walkthrough.toml through the real rules (rules.hpp), at the level of
// actions and answers. It never touches saves or screens.

#include "tandem/walkthrough.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

#include "content.hpp"
#include "loader.hpp"
#include "rules.hpp"
#include "text.hpp"

namespace tandem {

using namespace detail;

namespace {

bool anyActionSets(const RoleContent& role, std::string_view flag) {
  const int f = role.findFlag(flag);
  if (f < 0) {
    return false;
  }
  for (const Scene& scene : role.scenes) {
    for (const Action& action : scene.actions) {
      if (std::find(action.set.begin(), action.set.end(), static_cast<std::uint16_t>(f)) != action.set.end()) {
        return true;
      }
    }
  }
  return false;
}

bool anyActionLabelled(const RoleContent& role, const std::string& label) {
  for (const Scene& scene : role.scenes) {
    for (const Action& action : scene.actions) {
      if (action.label == label) {
        return true;
      }
    }
  }
  return false;
}

// Checks what the walkthrough expects against the content before playing,
// so a typo in an expectation can't pass (spec: "flags and items must name
// flags that the content sets and items it declares").
std::string checkExpectations(const RoleContent& role, const WalkthroughSpec& spec) {
  const int end = role.findScene(spec.endScene);
  if (end < 0) {
    return "end_scene '" + spec.endScene + "' is not a scene of this role";
  }
  if (!role.scenes[static_cast<std::size_t>(end)].ending) {
    return "end_scene '" + spec.endScene + "' is not an ending";
  }
  for (const std::string& flag : spec.flags) {
    if (!anyActionSets(role, flag)) {
      return "flags: no action sets '" + flag + "'";
    }
  }
  for (const std::string& item : spec.items) {
    if (role.findItem(item) < 0) {
      return "items: '" + item + "' is not an item of this role";
    }
  }
  return "";
}

}  // namespace

WalkthroughResult runWalkthrough(Storage& content, const std::string& adventureDir, const std::string& roleId) {
  return runWalkthrough(content, adventureDir, roleId, kMaxRoleFileBytes, kMaxRoleValues);
}

WalkthroughResult runWalkthrough(Storage& content, const std::string& adventureDir, const std::string& roleId,
                                 std::size_t maxRoleBytes, std::size_t maxRoleValues) {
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
  if (!loadRole(content, adventure, adventure.roles[static_cast<std::size_t>(roleIndex)], role, error,
                RoleLimits{maxRoleBytes, maxRoleValues})) {
    result.message = error;
    return result;
  }
  switch (loadWalkthrough(content, adventureDir, roleId, spec, error)) {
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
  result.message = checkExpectations(role, spec);
  if (!result.message.empty()) {
    return result;
  }

  RoleState state = freshState(role);
  std::vector<std::uint16_t> visible;
  for (std::size_t i = 0; i < spec.steps.size(); ++i) {
    const WalkthroughStep& step = spec.steps[i];
    const std::string where = "step " + std::to_string(i + 1) + " (\"" + step.label + "\"): ";
    const Scene& scene = role.scenes[state.scene];
    // Labels are compared in display form, so a typographic quote in the
    // content matches a straight one in the walkthrough.
    const std::string label = normalizeLine(step.label);
    visibleActions(role, state, visible);
    const Action* shown = nullptr;
    for (std::uint16_t a : visible) {
      if (scene.actions[a].label == label) {
        shown = &scene.actions[a];
        break;
      }
    }

    if (step.hidden) {
      // A hidden step proves a lock holds, so a label that exists nowhere
      // (a typo) must not pass.
      if (!anyActionLabelled(role, label)) {
        result.message = where + "no action in this role has this label";
        return result;
      }
      if (shown != nullptr) {
        result.message = where + "the action is visible in scene '" + scene.id + "', but the step says hidden";
        return result;
      }
      result.stepsRun = i + 1;
      continue;
    }

    if (shown == nullptr) {
      result.message = where + "no visible action with this label in scene '" + scene.id + "'";
      return result;
    }
    if (!shown->isPrompt) {
      if (step.hasAnswer) {
        result.message = where + "the action is not a prompt, so it takes no answer";
        return result;
      }
      applyAction(*shown, state);
      result.stepsRun = i + 1;
      continue;
    }
    if (!step.hasAnswer) {
      result.message = where + "the action is a prompt and needs an answer";
      return result;
    }
    // The answer must be one a player could type, wrong ones included.
    const std::string why = untypeableReason(step.answer, shown->maxLength);
    if (!why.empty()) {
      result.message = where + "the answer '" + step.answer + "' " + why;
      return result;
    }
    const bool accepted = answerAccepted(*shown, step.answer);
    if (step.wrong) {
      // Rejected, and so nothing changes: the rules never apply a rejected
      // answer, exactly as in the game.
      if (accepted) {
        result.message = where + "the answer '" + step.answer + "' was accepted, but the step says wrong = true";
        return result;
      }
    } else {
      if (!accepted) {
        result.message = where + "the answer '" + step.answer + "' was rejected";
        return result;
      }
      applyAction(*shown, state);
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

bool adventureRoleIds(Storage& content, const std::string& adventureDir, std::vector<std::string>& ids,
                      std::string& error) {
  ids.clear();
  Adventure adventure;
  if (!loadAdventure(content, adventureDir, adventure, error)) {
    return false;
  }
  ids.reserve(adventure.roles.size());
  for (const RoleInfo& role : adventure.roles) {
    ids.push_back(role.id);
  }
  return true;
}

}  // namespace tandem

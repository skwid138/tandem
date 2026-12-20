#include "rules.hpp"

#include <algorithm>
#include <cstddef>

namespace tandem::detail {

RoleState freshState(const RoleSource& role) {
  RoleState s;
  s.scene = role.start();
  s.flags.assign(role.flagCount(), 0);
  s.items.assign(role.itemCount(), 0);
  return s;
}

RoleState freshState(const RoleContent& role) { return freshState(ModelSource(role)); }

bool conditionsHold(const RoleState& state, ConditionList conditions) {
  for (std::size_t k = 0; k < conditions.size(); ++k) {
    const Condition c = conditions[k];
    const bool on = c.kind == Condition::Kind::Flag ? state.flags[c.index] != 0 : state.items[c.index] != 0;
    if (on == c.negated) {
      return false;
    }
  }
  return true;
}

void visibleActions(const SceneRef& scene, const RoleState& state, std::vector<std::uint16_t>& out) {
  out.clear();
  for (std::size_t i = 0; i < scene.actionCount(); ++i) {
    if (conditionsHold(state, scene.action(i).showIf())) {
      out.push_back(static_cast<std::uint16_t>(i));
    }
  }
}

void visibleActions(const RoleContent& role, const RoleState& state, std::vector<std::uint16_t>& out) {
  visibleActions(SceneRef(role.scenes[state.scene]), state, out);
}

namespace {

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }

char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

// normalizeAnswer(typed) == answer, without building the normalized string:
// a submitted answer must not allocate.
bool matches(std::string_view typed, std::string_view answer) {
  std::size_t k = 0;
  for (char c : typed) {
    if (isSpace(c)) {
      continue;
    }
    if (k >= answer.size() || upper(c) != answer[k]) {
      return false;
    }
    ++k;
  }
  return k == answer.size();
}

}  // namespace

bool answerAccepted(const ActionRef& action, std::string_view typed) {
  for (std::size_t k = 0; k < action.answerCount(); ++k) {
    if (matches(typed, action.answer(k))) {
      return true;
    }
  }
  return false;
}

bool applyAction(const ActionRef& action, RoleState& state) {
  // Work out the change before applying anything: an effect only counts if
  // the final value differs, and "clear x" followed by "set x" ends with x
  // set. No copy of the state, so an action allocates nothing.
  const IndexList clear = action.clear();
  const IndexList set = action.set();
  const IndexList take = action.take();
  const IndexList give = action.give();
  const int target = action.gotoScene();
  bool changed = target >= 0 && target != state.scene;
  for (std::size_t k = 0; k < clear.size(); ++k) {
    const std::uint16_t f = clear[k];
    changed = changed || state.flags[f] != (set.contains(f) ? 1 : 0);
  }
  for (std::size_t k = 0; k < set.size(); ++k) {
    changed = changed || state.flags[set[k]] != 1;
  }
  for (std::size_t k = 0; k < take.size(); ++k) {
    const std::uint16_t i = take[k];
    changed = changed || state.items[i] != (give.contains(i) ? 1 : 0);
  }
  for (std::size_t k = 0; k < give.size(); ++k) {
    changed = changed || state.items[give[k]] != 1;
  }

  for (std::size_t k = 0; k < clear.size(); ++k) {
    state.flags[clear[k]] = 0;
  }
  for (std::size_t k = 0; k < set.size(); ++k) {
    state.flags[set[k]] = 1;
  }
  for (std::size_t k = 0; k < take.size(); ++k) {
    state.items[take[k]] = 0;
  }
  for (std::size_t k = 0; k < give.size(); ++k) {
    state.items[give[k]] = 1;
  }
  if (target >= 0) {
    state.scene = static_cast<std::uint16_t>(target);
  }
  return changed;
}

PortableState toPortable(const RoleSource& role, const RoleState& state) {
  PortableState p;
  p.scene = std::string(role.sceneId(state.scene));
  for (std::size_t i = 0; i < role.flagCount(); ++i) {
    if (state.flags[i] != 0) {
      p.flags.emplace_back(role.flagName(i));
    }
  }
  p.flags.insert(p.flags.end(), state.extraFlags.begin(), state.extraFlags.end());
  std::sort(p.flags.begin(), p.flags.end());
  p.flags.erase(std::unique(p.flags.begin(), p.flags.end()), p.flags.end());
  for (std::size_t i = 0; i < role.itemCount(); ++i) {
    if (state.items[i] != 0) {
      p.items.emplace_back(role.itemId(i));
    }
  }
  std::sort(p.items.begin(), p.items.end());
  return p;
}

PortableState toPortable(const RoleContent& role, const RoleState& state) {
  return toPortable(ModelSource(role), state);
}

RoleState fromPortable(const RoleSource& role, const PortableState& portable) {
  RoleState s = freshState(role);
  const int scene = role.findScene(portable.scene);
  if (scene >= 0) {
    s.scene = static_cast<std::uint16_t>(scene);
  }
  for (const std::string& name : portable.flags) {
    const int f = role.findFlag(name);
    if (f >= 0) {
      s.flags[static_cast<std::size_t>(f)] = 1;
    } else {
      s.extraFlags.push_back(name);
    }
  }
  std::sort(s.extraFlags.begin(), s.extraFlags.end());
  s.extraFlags.erase(std::unique(s.extraFlags.begin(), s.extraFlags.end()), s.extraFlags.end());
  for (const std::string& id : portable.items) {
    const int i = role.findItem(id);
    if (i >= 0) {
      s.items[static_cast<std::size_t>(i)] = 1;
    }
  }
  return s;
}

RoleState fromPortable(const RoleContent& role, const PortableState& portable) {
  return fromPortable(ModelSource(role), portable);
}

}  // namespace tandem::detail

#include "rules.hpp"

#include <algorithm>
#include <cstddef>

#include "text.hpp"

namespace tandem::detail {

RoleState freshState(const RoleContent& role) {
  RoleState s;
  s.scene = role.start;
  s.flags.assign(role.flags.size(), 0);
  s.items.assign(role.items.size(), 0);
  return s;
}

bool conditionsHold(const RoleState& state, const std::vector<Condition>& conditions) {
  for (const Condition& c : conditions) {
    const bool on = c.kind == Condition::Kind::Flag ? state.flags[c.index] != 0 : state.items[c.index] != 0;
    if (on == c.negated) {
      return false;
    }
  }
  return true;
}

void visibleActions(const RoleContent& role, const RoleState& state, std::vector<std::uint16_t>& out) {
  out.clear();
  const Scene& scene = role.scenes[state.scene];
  for (std::size_t i = 0; i < scene.actions.size(); ++i) {
    if (conditionsHold(state, scene.actions[i].showIf)) {
      out.push_back(static_cast<std::uint16_t>(i));
    }
  }
}

bool answerAccepted(const Action& action, std::string_view typed) {
  const std::string normalized = normalizeAnswer(typed);
  return std::find(action.answers.begin(), action.answers.end(), normalized) != action.answers.end();
}

namespace {
bool assign(std::vector<std::uint8_t>& bits, std::uint16_t index, std::uint8_t value) {
  const bool changed = bits[index] != value;
  bits[index] = value;
  return changed;
}
}  // namespace

bool applyAction(const Action& action, RoleState& state) {
  // Compare the whole state afterwards rather than OR-ing per-effect
  // changes: "clear x" then "set x" leaves x as it was.
  const RoleState before = state;
  for (std::uint16_t f : action.clear) {
    assign(state.flags, f, 0);
  }
  for (std::uint16_t f : action.set) {
    assign(state.flags, f, 1);
  }
  for (std::uint16_t i : action.take) {
    assign(state.items, i, 0);
  }
  for (std::uint16_t i : action.give) {
    assign(state.items, i, 1);
  }
  if (action.gotoScene >= 0) {
    state.scene = static_cast<std::uint16_t>(action.gotoScene);
  }
  return state.scene != before.scene || state.flags != before.flags || state.items != before.items;
}

PortableState toPortable(const RoleContent& role, const RoleState& state) {
  PortableState p;
  p.scene = role.scenes[state.scene].id;
  for (std::size_t i = 0; i < role.flags.size(); ++i) {
    if (state.flags[i] != 0) {
      p.flags.push_back(role.flags[i]);
    }
  }
  p.flags.insert(p.flags.end(), state.extraFlags.begin(), state.extraFlags.end());
  std::sort(p.flags.begin(), p.flags.end());
  p.flags.erase(std::unique(p.flags.begin(), p.flags.end()), p.flags.end());
  for (std::size_t i = 0; i < role.items.size(); ++i) {
    if (state.items[i] != 0) {
      p.items.push_back(role.items[i].id);
    }
  }
  std::sort(p.items.begin(), p.items.end());
  return p;
}

RoleState fromPortable(const RoleContent& role, const PortableState& portable) {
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

}  // namespace tandem::detail

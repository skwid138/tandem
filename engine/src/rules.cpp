#include "rules.hpp"

#include <algorithm>
#include <cstddef>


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

namespace {

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }

char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

// normalizeAnswer(typed) == answer, without building the normalized string:
// a submitted answer must not allocate.
bool matches(std::string_view typed, const std::string& answer) {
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

bool contains(const std::vector<std::uint16_t>& list, std::uint16_t value) {
  return std::find(list.begin(), list.end(), value) != list.end();
}

}  // namespace

bool answerAccepted(const Action& action, std::string_view typed) {
  for (const std::string& answer : action.answers) {
    if (matches(typed, answer)) {
      return true;
    }
  }
  return false;
}

bool applyAction(const Action& action, RoleState& state) {
  // Work out the change before applying anything: an effect only counts if
  // the final value differs, and "clear x" followed by "set x" ends with x
  // set. No copy of the state, so an action allocates nothing.
  bool changed = action.gotoScene >= 0 && action.gotoScene != state.scene;
  for (std::uint16_t f : action.clear) {
    changed = changed || state.flags[f] != (contains(action.set, f) ? 1 : 0);
  }
  for (std::uint16_t f : action.set) {
    changed = changed || state.flags[f] != 1;
  }
  for (std::uint16_t i : action.take) {
    changed = changed || state.items[i] != (contains(action.give, i) ? 1 : 0);
  }
  for (std::uint16_t i : action.give) {
    changed = changed || state.items[i] != 1;
  }

  for (std::uint16_t f : action.clear) {
    state.flags[f] = 0;
  }
  for (std::uint16_t f : action.set) {
    state.flags[f] = 1;
  }
  for (std::uint16_t i : action.take) {
    state.items[i] = 0;
  }
  for (std::uint16_t i : action.give) {
    state.items[i] = 1;
  }
  if (action.gotoScene >= 0) {
    state.scene = static_cast<std::uint16_t>(action.gotoScene);
  }
  return changed;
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

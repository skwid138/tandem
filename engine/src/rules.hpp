#pragma once

// The game rules of docs/content-format.md, independent of screens and saves,
// so the UI and the walkthrough runner apply exactly the same rules.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "content.hpp"
#include "role_source.hpp"

namespace tandem::detail {

// One role's progress, indexed against its RoleContent.
struct RoleState {
  std::uint16_t scene = 0;
  std::vector<std::uint8_t> flags;  // by RoleContent::flags index; 1 = set
  std::vector<std::uint8_t> items;  // by RoleContent::items index; 1 = carried
  // Flags from a save or a reload that the current content never mentions.
  // ADR-0004 keeps flags across content changes, so they stay; sorted.
  std::vector<std::string> extraFlags;
};

// The same progress by name, independent of content indices: what a save
// record holds and what survives reloadContent().
struct PortableState {
  std::string scene;
  std::vector<std::string> flags;  // sorted
  std::vector<std::string> items;  // sorted
};

// The rules read content through role_source.hpp (the content seam),
// so every candidate representation plays by exactly the same code. The
// RoleContent overloads serve the walkthrough runner and the tests.
RoleState freshState(const RoleSource& role);
RoleState freshState(const RoleContent& role);

bool conditionsHold(const RoleState& state, ConditionList conditions);

// Replaces `out` with the indices of `scene`'s visible actions, in file
// order. Doesn't allocate once `out` has capacity.
void visibleActions(const SceneRef& scene, const RoleState& state, std::vector<std::uint16_t>& out);
// The current scene's (state.scene).
void visibleActions(const RoleContent& role, const RoleState& state, std::vector<std::uint16_t>& out);

// Uppercase, whitespace removed, then compared with each accepted answer.
bool answerAccepted(const ActionRef& action, std::string_view typed);

// Applies the effects in the spec's order: clear, set, take, give, then the
// move to goto. Returns true when anything changed (so a save is due).
bool applyAction(const ActionRef& action, RoleState& state);

PortableState toPortable(const RoleSource& role, const RoleState& state);
PortableState toPortable(const RoleContent& role, const RoleState& state);

// ADR-0004's rules for content that changed since the state was made: unknown
// items are dropped, flags are kept, and a scene that no longer exists sends
// the role back to its start scene.
RoleState fromPortable(const RoleSource& role, const PortableState& portable);
RoleState fromPortable(const RoleContent& role, const PortableState& portable);

}  // namespace tandem::detail

#pragma once

// Plays a role's walkthrough through Game twice, once from its TOML and once
// from its compiled package, and compares the two as a player and the save
// files would see them. The engine's walkthrough runner (tandem/walkthrough
// .hpp) checks the content's logic on the loaded TOML; this checks that the
// device's compiled path plays that same content the same way, through the
// same Game the firmware runs. Host only.

#include <cstddef>
#include <string>

#include "tandem/storage.hpp"

namespace tandem::host {

struct SourceComparison {
  bool passed = false;
  bool skipped = false;           // the role has no walkthrough: not a failure
  // The role is over the TOML path's limits (only its package plays on the
  // device): its package was played against the rules alone, with no TOML
  // Game or TOML saves to compare.
  bool packageOnly = false;
  std::size_t stepsRun = 0;       // walkthrough steps checked, hidden ones included
  std::size_t savesCompared = 0;  // steps after which both sets of save files were compared
  std::size_t resumesCompared = 0;
  std::string message;  // why it failed, or why it was skipped
};

// `toml` holds <dir>/adventure.toml, the role's TOML and walkthrough.toml;
// `packages` holds <dir>/adventure.toml and the role's package (a
// CompilingStorage over `toml` compiles it fresh; a staged folder holds the
// compiler's output). Each step of the walkthrough is played by key presses
// in both Games, choosing an action by its place among the visible actions
// (the rules on the TOML model say which), so a long label or a long menu
// needs no reading of the screen. Both Games get the same keys in lockstep
// and must show the same screen, text included, on every screen they pass
// through (scenes, actions, messages, prompts); after every step both must
// be in the scene the rules reached with the same flags and items, and have
// written the same save files byte for byte. At every
// seventh step and the last, the TOML Game's saves are resumed by a fresh
// Game of each kind, which must show the same screen and write nothing. At
// the end both must be on the walkthrough's ending with its flags and items.
// After every step, and on every resume, the package Game must also be in the
// rules' scene with the rules' flags and items: the only comparison for a role
// over the TOML path's limits (packageOnly), which the TOML Game can't open.
SourceComparison compareSources(Storage& toml, Storage& packages, const std::string& dir, const std::string& roleId);

}  // namespace tandem::host

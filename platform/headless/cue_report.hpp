#pragma once

#include <cstddef>

#include "json.hpp"
#include "tandem/game.hpp"

namespace tandem::headless {

// Drains `game`'s cues (Game::takeCues) into `cues`, a JSON array, as
// {"step": <step>, "cue": "<name>"} objects in the order they were made.
void appendCues(Game& game, std::size_t step, Json& cues);

}  // namespace tandem::headless

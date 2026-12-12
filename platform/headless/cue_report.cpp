#include "cue_report.hpp"

#include <cstdint>

#include "tandem/cue.hpp"

namespace tandem::headless {

void appendCues(Game& game, std::size_t step, Json& cues) {
  Cue buffer[16];
  for (std::size_t n = game.takeCues(buffer, 16); n > 0; n = game.takeCues(buffer, 16)) {
    for (std::size_t i = 0; i < n; ++i) {
      Json entry = Json::object();
      entry.set("step", Json::number(static_cast<std::int64_t>(step)));
      entry.set("cue", Json::string(cueName(buffer[i])));
      cues.push(std::move(entry));
    }
  }
}

}  // namespace tandem::headless

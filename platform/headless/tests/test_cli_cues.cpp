// `play` reports the game's cues (tandem/cue.hpp), with the step that made
// them, so a key script's sounds can be checked without producing audio.

#include <doctest.h>

#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

#include "headless_cli.hpp"

namespace fs = std::filesystem;
using tandem::headless::runHeadless;

namespace {

const std::string kContent = (fs::path(TANDEM_SOURCE_DIR) / "content").string();

// Plays the example's archivist; an empty `keys` passes no --keys at all.
std::string play(const std::string& keys, int& code) {
  std::vector<std::string> args = {"play", "--content", kContent, "--adventure", "example", "--role", "archivist"};
  if (!keys.empty()) {
    args.push_back("--keys");
    args.push_back(keys);
  }
  std::ostringstream out;
  std::ostringstream err;
  code = runHeadless(args, out, err);
  return out.str();
}

// The "cues" array's entries as "step:cue", in order. The report is
// pretty-printed with one member per line.
std::vector<std::string> cuesIn(const std::string& report) {
  std::vector<std::string> cues;
  const std::size_t start = report.find("\"cues\": [");
  if (start == std::string::npos) {
    return {"<no cues array>"};
  }
  std::istringstream lines(report.substr(start));
  std::string line;
  std::string step;
  std::getline(lines, line);  // "cues": [
  if (line.find(']') != std::string::npos) {
    return cues;  // empty: "cues": []
  }
  while (std::getline(lines, line) && line.find("  ]") != 0 && line != "  ]," && line != "  ]") {
    const std::size_t s = line.find("\"step\": ");
    if (s != std::string::npos) {
      step = line.substr(s + 8);
      if (!step.empty() && step.back() == ',') {
        step.pop_back();
      }
    }
    const std::size_t c = line.find("\"cue\": \"");
    if (c != std::string::npos) {
      cues.push_back(step + ":" + line.substr(c + 8, line.find('"', c + 8) - (c + 8)));
    }
  }
  return cues;
}

}  // namespace

TEST_CASE("play reports each cue with the step that made it") {
  int code = -1;
  const std::string report = play("wait:5000 enter down esc", code);
  CHECK(code == 0);
  CHECK(cuesIn(report) == std::vector<std::string>{"1:reveal", "2:select", "3:move", "4:back"});
}

TEST_CASE("play without cues reports an empty array") {
  int code = -1;
  const std::string report = play("", code);
  CHECK(code == 0);
  CHECK(report.find("\"cues\": []") != std::string::npos);
  CHECK(cuesIn(report).empty());
}

TEST_CASE("a prompt's cues: keystrokes, then the verdict") {
  int code = -1;
  // The archivist's cabinet dials: a wrong code, then back out.
  const std::string report = play("wait:5000 enter type:1 type:12 enter", code);
  CHECK(code == 0);
  CHECK(cuesIn(report) ==
        std::vector<std::string>{"1:reveal", "2:select", "3:select", "4:keystroke", "5:keystroke", "6:rejected"});
}

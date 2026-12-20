#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace tandem::desktop {

inline constexpr int kMinScale = 1;
inline constexpr int kMaxScale = 8;

// tandem-sim's command line, parsed. Paths are used as given, relative to the
// working directory.
struct SimOptions {
  std::string contentRoot = "content";
  std::string adventure = "example";
  std::string savesDir = "saves";
  std::string screenshotsDir = "out";
  int scale = 3;
  // One entry per view, left to right. An empty id shows the game's role
  // selection screen.
  std::vector<std::string> roles = {"", ""};
  // Every adventure in contentRoot, on each view's library screen;
  // adventure and roles are then chosen with the game's keys.
  bool library = false;
  // Main-loop iterations before exiting, for smoke tests; 0 runs until quit.
  std::uint64_t frames = 0;
  // Play the games' cue sounds from the start (F10 toggles them anyway).
  bool sound = false;
  // Read each role from its compiled package, compiled fresh from its TOML
  // whenever that changes, as the compiled-content firmware reads it.
  bool compiled = false;
};

struct SimOptionsResult {
  enum class Status { Run, Help, UsageError };
  Status status = Status::UsageError;
  SimOptions options;
  std::string error;  // set for UsageError
};

// Parses the arguments after the program name.
SimOptionsResult parseSimOptions(const std::vector<std::string>& args);

extern const char* const kSimHelp;

// Each view is one simulated device. The left one is player 1 (F1), the right
// one player 2 (F2); a single --role view is player 1.
std::string playerLabel(std::size_t viewIndex);  // "p1", "p2"

// Each device has its own saves root, as each Cardputer has its own SD card,
// so two views never share save files even when they play the same role.
std::filesystem::path savesRootFor(const SimOptions& options, std::size_t viewIndex);

// "<stamp>-<counter>-<player>-<role>.png", with anything outside
// [A-Za-z0-9_-] in the role replaced by '_' so a role id can't steer the path.
// An empty role becomes "select".
std::string screenshotFileName(const std::string& stamp, unsigned counter, const std::string& player,
                               const std::string& role);

}  // namespace tandem::desktop

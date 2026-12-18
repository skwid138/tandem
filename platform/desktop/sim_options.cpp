#include "sim_options.hpp"

#include <cstdio>
#include <optional>

namespace tandem::desktop {

const char* const kSimHelp = R"(tandem-sim: the desktop simulator. Two games side by side, one per player.

Usage:
  tandem-sim [--content <root>] [--adventure <dir> | --library] [--saves <dir>]
             [--screenshots-dir <dir>] [--scale <n>]
             [--role <id> | --roles <left>,<right>] [--frames <n>] [--sound]
             [--compiled]
  tandem-sim -h | --help

Options (an option's value may also be given as --option=value):
  --content <root>         directory holding adventures (default: content)
  --adventure <dir>        adventure directory inside <root> (default: example)
  --library                every adventure directory in <root>, on a library
                           screen in each view; the game's keys choose the
                           adventure and the role (not with --adventure,
                           --role or --roles)
  --saves <dir>            saves root; player 1 uses <dir>/p1 and player 2
                           <dir>/p2, like two SD cards (default: saves)
  --screenshots-dir <dir>  where F12 writes 240x135 PNGs (default: out)
  --scale <n>              integer pixel scale, 1..8 (default: 3)
  --role <id>              one view only, playing <id>
  --roles <left>,<right>   the roles of the left and right views
                           (default: both views show role selection)
  --frames <n>             exit after <n> frames (smoke tests)
  --sound                  play the games' sounds from the start (off by
                           default; F10 toggles them). The left player is
                           heard on the left, the right player on the right
  --compiled               read each role from its compiled package, as the
                           compiled-content firmware does: compiled fresh
                           from the role's TOML whenever it changes (F5 or
                           Enter on an error screen picks up an edit). A
                           folder staged by tandem-headless compile, with no
                           role TOML, plays as it is. A compile error is
                           logged

Controls:
  Game keys go to the active view: printable characters, arrows, Enter,
  Backspace, Escape (on a scene: the game's menu) and Tab. Simulator keys:
  F1 / F2         make the left / right view active (or click a view)
  F5              reload the active view's content (Shift+F5: both views)
  F6              reset the active view's role: discards its saved progress
                  (logs "progress reset", or "reset failed: old progress may
                  return" if the fresh state couldn't be saved)
  F10             sound on or off (if audio can't start, the log says why
                  and the simulator stays silent)
  F12             save a PNG screenshot of each view
  Ctrl+Q          quit (closing the window also quits)
  On a Mac keyboard, hold fn for F-keys unless they are set as standard
  function keys.

The window is presented at most about 30 times a second (33 ms apart), like
the device's display pushes; the last change is always shown.

Exit codes:
  0  success
  1  runtime failure (window, renderer or texture creation)
  2  usage error
  3  SDL video could not start (no display or video driver)
)";

namespace {

std::optional<long long> parseInteger(const std::string& text) {
  if (text.empty() || text.size() > 12) {
    return std::nullopt;
  }
  long long value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') {
      return std::nullopt;
    }
    value = value * 10 + (c - '0');
  }
  return value;
}

SimOptionsResult usage(std::string message) {
  SimOptionsResult r;
  r.status = SimOptionsResult::Status::UsageError;
  r.error = std::move(message);
  return r;
}

}  // namespace

SimOptionsResult parseSimOptions(const std::vector<std::string>& args) {
  SimOptions o;
  bool sawRole = false;
  bool sawRoles = false;
  bool sawAdventure = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (arg == "-h" || arg == "--help") {
      SimOptionsResult r;
      r.status = SimOptionsResult::Status::Help;
      return r;
    }
    const std::size_t eq = arg.find('=');
    const std::string name = arg.substr(0, eq);
    if (name == "--sound") {
      if (eq != std::string::npos) {
        return usage("option --sound takes no value");
      }
      o.sound = true;
      continue;
    }
    if (name == "--library") {
      if (eq != std::string::npos) {
        return usage("option --library takes no value");
      }
      o.library = true;
      continue;
    }
    if (name == "--compiled") {
      if (eq != std::string::npos) {
        return usage("option --compiled takes no value");
      }
      o.compiled = true;
      continue;
    }
    static const char* const kNames[] = {"--content", "--adventure", "--saves", "--screenshots-dir",
                                         "--scale",   "--role",      "--roles", "--frames"};
    bool known = false;
    for (const char* n : kNames) {
      known = known || name == n;
    }
    if (!known) {
      return usage("unknown option '" + arg + "'");
    }
    std::string value;
    if (eq != std::string::npos) {
      value = arg.substr(eq + 1);
    } else {
      if (i + 1 >= args.size() || args[i + 1].rfind("--", 0) == 0) {
        return usage("option " + name + " needs a value");
      }
      value = args[++i];
    }
    if (value.empty()) {
      return usage("option " + name + " needs a non-empty value");
    }

    if (name == "--content") {
      o.contentRoot = value;
    } else if (name == "--adventure") {
      sawAdventure = true;
      o.adventure = value;
    } else if (name == "--saves") {
      o.savesDir = value;
    } else if (name == "--screenshots-dir") {
      o.screenshotsDir = value;
    } else if (name == "--scale") {
      const auto n = parseInteger(value);
      if (!n || *n < kMinScale || *n > kMaxScale) {
        return usage("--scale must be a whole number from " + std::to_string(kMinScale) + " to " +
                     std::to_string(kMaxScale) + ", not '" + value + "'");
      }
      o.scale = static_cast<int>(*n);
    } else if (name == "--frames") {
      const auto n = parseInteger(value);
      if (!n || *n < 1) {
        return usage("--frames must be a whole number of at least 1, not '" + value + "'");
      }
      o.frames = static_cast<std::uint64_t>(*n);
    } else if (name == "--role") {
      sawRole = true;
      o.roles = {value};
    } else if (name == "--roles") {
      sawRoles = true;
      const std::size_t comma = value.find(',');
      const std::string left = value.substr(0, comma);
      const std::string right = comma == std::string::npos ? std::string() : value.substr(comma + 1);
      if (comma == std::string::npos || left.empty() || right.empty() || right.find(',') != std::string::npos) {
        return usage("--roles needs exactly two role ids, <left>,<right>, not '" + value + "'");
      }
      o.roles = {left, right};
    }
  }
  if (sawRole && sawRoles) {
    return usage("use --role or --roles, not both");
  }
  if (o.library && (sawAdventure || sawRole || sawRoles)) {
    return usage("--library chooses the adventure and the roles on screen: drop --adventure, --role and --roles");
  }
  SimOptionsResult r;
  r.status = SimOptionsResult::Status::Run;
  r.options = o;
  return r;
}

std::string playerLabel(std::size_t viewIndex) { return "p" + std::to_string(viewIndex + 1); }

std::filesystem::path savesRootFor(const SimOptions& options, std::size_t viewIndex) {
  return std::filesystem::path(options.savesDir) / playerLabel(viewIndex);
}

std::string screenshotFileName(const std::string& stamp, unsigned counter, const std::string& player,
                               const std::string& role) {
  std::string safeRole = role.empty() ? "select" : role;
  for (char& c : safeRole) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!ok) {
      c = '_';
    }
  }
  char count[16];
  std::snprintf(count, sizeof count, "%02u", counter);
  return stamp + "-" + count + "-" + player + "-" + safeRole + ".png";
}

}  // namespace tandem::desktop

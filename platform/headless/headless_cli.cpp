#include "headless_cli.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <system_error>

#include <toml.hpp>

#include "host_storage.hpp"
#include "json.hpp"
#include "key_script.hpp"
#include "png_writer.hpp"
#include "tandem/framebuffer.hpp"
#include "tandem/game.hpp"
#include "tandem/walkthrough.hpp"

namespace tandem::headless {

namespace fs = std::filesystem;

namespace {

constexpr const char* kProgram = "tandem-headless";

constexpr const char* kHelp = R"(tandem-headless: play tandem adventures without a window.

Usage:
  tandem-headless walkthrough --content <root> --adventure <dir> [--role <id>]
  tandem-headless play --content <root> --adventure <dir> --role <id>
                       [--saves <dir>] [--keys <script> | --keys-file <path>]
                       [--screenshot <out.png>] [--screenshots-dir <dir>]
  tandem-headless -h | --help

Commands:
  walkthrough  Play <dir>/walkthrough.toml through the engine for one role, or
               for every role listed in <dir>/adventure.toml, and report each.
  play         Start one role, feed it a key script and report the final game
               snapshot. Without --saves, saves go to a temporary directory
               that is removed afterwards, so every run starts fresh.

Options (an option's value may also be given as --option=value):
  --content <root>         directory holding adventures, e.g. content
  --adventure <dir>        adventure directory inside <root>, e.g. example
  --role <id>              role id from adventure.toml
  --saves <dir>            play: keep saves in <dir> (created as needed)
  --keys <script>          play: the key script, inline
  --keys-file <path>       play: read the key script from a file
  --screenshot <out.png>   play: write the final frame as a 240x135 PNG
  --screenshots-dir <dir>  play: write step-0000.png before the first step and
                           step-NNNN.png after each step (a typed character
                           or a wait is one step)

Key scripts (whitespace-separated words):
  enter esc up down left right tab bksp   named keys
  space                                   a space
  type:<text>                             each character of <text>
  wait:<ms>                               advance the game clock
  "type:two words" or type:"two words" groups spaces; # starts a comment.
  Example: --keys 'wait:5000 type:1 enter "type:two words" enter'

Output: one JSON object with "version": 1 on stdout, once the arguments are
valid. Logs and errors go to stderr.

Exit codes:
  0  success: every walkthrough passed, or play ended on a non-error screen
  1  soft failure: a walkthrough failed, play ended on the error screen, or
     adventure.toml does not parse or lists no roles
  2  usage error, including a malformed key script
  3  missing dependency (reserved; the runner has none)
  5  I/O failure: content root, adventure.toml or key file unreadable, or a
     screenshot not written
)";

struct Options {
  std::string command;
  std::optional<std::string> content;
  std::optional<std::string> adventure;
  std::optional<std::string> role;
  std::optional<std::string> saves;
  std::optional<std::string> keys;
  std::optional<std::string> keysFile;
  std::optional<std::string> screenshot;
  std::optional<std::string> screenshotsDir;
};

struct OptionSpec {
  const char* name;
  std::optional<std::string> Options::*field;
  bool playOnly;
};

const OptionSpec kOptionSpecs[] = {
    {"--content", &Options::content, false},
    {"--adventure", &Options::adventure, false},
    {"--role", &Options::role, false},
    {"--saves", &Options::saves, true},
    {"--keys", &Options::keys, true},
    {"--keys-file", &Options::keysFile, true},
    {"--screenshot", &Options::screenshot, true},
    {"--screenshots-dir", &Options::screenshotsDir, true},
};

bool isHelp(const std::string& arg) { return arg == "-h" || arg == "--help"; }

// Parses the arguments. Returns an empty string on success, otherwise the
// usage problem. Sets `help` when help was asked for anywhere.
std::string parseOptions(const std::vector<std::string>& args, Options& o, bool& help) {
  help = false;
  if (args.empty()) {
    return "missing command (walkthrough or play)";
  }
  if (isHelp(args[0]) || args[0] == "help") {
    help = true;
    return {};
  }
  o.command = args[0];
  if (o.command != "walkthrough" && o.command != "play") {
    return "unknown command '" + o.command + "' (expected walkthrough or play)";
  }
  for (std::size_t i = 1; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (isHelp(arg)) {
      help = true;
      return {};
    }
    const std::size_t eq = arg.find('=');
    const std::string name = arg.substr(0, eq);
    const OptionSpec* spec = nullptr;
    for (const auto& candidate : kOptionSpecs) {
      if (name == candidate.name) {
        spec = &candidate;
      }
    }
    if (spec == nullptr) {
      return "unknown option '" + arg + "' for " + o.command;
    }
    if (spec->playOnly && o.command != "play") {
      return std::string("option ") + spec->name + " applies to play only";
    }
    std::string value;
    if (eq != std::string::npos) {
      value = arg.substr(eq + 1);
    } else {
      // A following option is a forgotten value, not a value that happens to
      // start with "--".
      if (i + 1 >= args.size() || args[i + 1].rfind("--", 0) == 0) {
        return std::string("option ") + spec->name + " needs a value";
      }
      value = args[++i];
    }
    if (value.empty()) {
      return std::string("option ") + spec->name + " needs a non-empty value";
    }
    o.*(spec->field) = value;
  }
  if (!o.content) {
    return "missing --content <root>";
  }
  if (!o.adventure) {
    return "missing --adventure <dir>";
  }
  if (o.command == "play") {
    if (!o.role) {
      return "play needs --role <id>";
    }
    if (o.keys && o.keysFile) {
      return "use --keys or --keys-file, not both";
    }
  }
  return {};
}

int usageError(std::ostream& err, const std::string& message) {
  err << kProgram << ": usage error: " << message << "\n"
      << "Run '" << kProgram << " --help' for usage.\n";
  return kExitUsage;
}

Json baseReport(const Options& o) {
  Json report = Json::object();
  report.set("version", Json::number(1));
  report.set("command", Json::string(o.command));
  report.set("adventure", Json::string(*o.adventure));
  if (o.role) {
    report.set("role", Json::string(*o.role));
  }
  report.set("ok", Json::boolean(false));
  return report;
}

// Reports a failure after the arguments were accepted: a JSON object with the
// error on stdout, and the error on stderr.
int fail(Json report, int code, const std::string& message, std::ostream& out, std::ostream& err) {
  err << kProgram << ": error: " << message << "\n";
  report.set("ok", Json::boolean(false));
  report.set("error", Json::string(message));
  out << report.dump() << "\n";
  return code;
}

bool isDirectory(const std::string& path) {
  std::error_code ec;
  return fs::is_directory(path, ec);
}

std::optional<std::string> readFile(const std::string& path) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) {
    return std::nullopt;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (in.bad()) {
    return std::nullopt;
  }
  return data;
}

Json stringArray(const std::vector<std::string>& values) {
  Json a = Json::array();
  for (const auto& v : values) {
    a.push(Json::string(v));
  }
  return a;
}

int runWalkthroughCommand(const Options& o, std::ostream& out, std::ostream& err) {
  Json report = baseReport(o);
  if (!isDirectory(*o.content)) {
    return fail(report, kExitIo, "content root is not a directory: " + *o.content, out, err);
  }
  host::HostStorage content(*o.content);

  std::vector<std::string> roles;
  if (o.role) {
    roles.push_back(*o.role);
  } else {
    const std::string tomlPath = *o.adventure + "/adventure.toml";
    const auto text = content.read(tomlPath);
    if (!text) {
      return fail(report, kExitIo, "cannot read " + (fs::path(*o.content) / tomlPath).string(), out, err);
    }
    const RoleList list = roleIdsFromAdventureToml(*text);
    if (!list.ok) {
      return fail(report, kExitSoftFailure, tomlPath + ": " + list.error, out, err);
    }
    roles = list.ids;
  }

  bool allPassed = true;
  Json results = Json::array();
  for (const auto& role : roles) {
    const WalkthroughResult r = runWalkthrough(content, *o.adventure, role);
    allPassed = allPassed && r.passed;
    Json entry = Json::object();
    entry.set("role", Json::string(role));
    entry.set("passed", Json::boolean(r.passed));
    entry.set("stepsRun", Json::number(static_cast<std::int64_t>(r.stepsRun)));
    entry.set("message", Json::string(r.message));
    results.push(std::move(entry));
    if (r.passed) {
      err << kProgram << ": " << role << ": passed (" << r.stepsRun << " steps)\n";
    } else {
      err << kProgram << ": " << role << ": FAILED after " << r.stepsRun << " steps: " << r.message << "\n";
    }
  }
  report.set("ok", Json::boolean(allPassed));
  report.set("roles", std::move(results));
  out << report.dump() << "\n";
  return allPassed ? kExitOk : kExitSoftFailure;
}

// A fresh directory for saves that nobody asked to keep, removed on scope
// exit so play runs are reproducible and leave nothing behind.
class TemporaryDirectory {
 public:
  TemporaryDirectory() {
    std::random_device random;
    std::error_code ec;
    const fs::path base = fs::temp_directory_path(ec);
    if (ec) {
      return;
    }
    for (int attempt = 0; attempt < 16; ++attempt) {
      const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      const fs::path candidate = base / ("tandem-headless-" + std::to_string(stamp) + "-" + std::to_string(random()));
      if (fs::create_directory(candidate, ec) && !ec) {
        path_ = candidate;
        return;
      }
    }
  }
  ~TemporaryDirectory() {
    if (!path_.empty()) {
      std::error_code ec;
      fs::remove_all(path_, ec);
    }
  }
  TemporaryDirectory(const TemporaryDirectory&) = delete;
  TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

  const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

std::string stepFileName(std::size_t step) {
  char name[32];
  std::snprintf(name, sizeof name, "step-%04zu.png", step);
  return name;
}

Json snapshotJson(const GameSnapshot& s) {
  Json j = Json::object();
  j.set("screen", Json::string(s.screen));
  j.set("roleId", Json::string(s.roleId));
  j.set("sceneId", Json::string(s.sceneId));
  j.set("flags", stringArray(s.flags));
  j.set("items", stringArray(s.items));
  j.set("error", Json::string(s.error));
  return j;
}

int runPlayCommand(const Options& o, std::ostream& out, std::ostream& err) {
  Json report = baseReport(o);

  std::string scriptText;
  if (o.keysFile) {
    const auto text = readFile(*o.keysFile);
    if (!text) {
      return fail(report, kExitIo, "cannot read key file " + *o.keysFile, out, err);
    }
    scriptText = *text;
  } else if (o.keys) {
    scriptText = *o.keys;
  }
  const host::KeyScriptResult script = host::parseKeyScript(scriptText);
  if (!script.ok) {
    return usageError(err, "key script: " + script.error);
  }

  if (!isDirectory(*o.content)) {
    return fail(report, kExitIo, "content root is not a directory: " + *o.content, out, err);
  }
  std::unique_ptr<TemporaryDirectory> temporarySaves;
  fs::path savesRoot;
  if (o.saves) {
    savesRoot = *o.saves;
  } else {
    temporarySaves = std::make_unique<TemporaryDirectory>();
    if (temporarySaves->path().empty()) {
      return fail(report, kExitIo, "cannot create a temporary saves directory", out, err);
    }
    savesRoot = temporarySaves->path();
  }

  host::HostStorage content(*o.content);
  host::HostStorage saves(savesRoot);
  // 64,800 bytes: on the heap, as the framebuffer contract asks.
  auto frame = std::make_unique<Framebuffer>();
  Game game(content, saves, Game::Options{*o.adventure, *o.role});

  Json shots = Json::array();
  std::string writeError;
  auto capture = [&](std::size_t step, const std::string& input) {
    game.render(*frame);
    const fs::path path = fs::path(*o.screenshotsDir) / stepFileName(step);
    if (!host::writePng(*frame, path)) {
      writeError = "cannot write screenshot " + path.string();
      return false;
    }
    Json shot = Json::object();
    shot.set("step", Json::number(static_cast<std::int64_t>(step)));
    shot.set("input", Json::string(input));
    shot.set("path", Json::string(path.string()));
    shots.push(std::move(shot));
    return true;
  };

  if (o.screenshotsDir && !capture(0, "start")) {
    return fail(report, kExitIo, writeError, out, err);
  }
  std::size_t stepsRun = 0;
  for (const auto& step : script.steps) {
    if (step.kind == host::ScriptStep::Kind::Wait) {
      game.tick(step.waitMs);
    } else {
      game.handleKey(step.key);
    }
    ++stepsRun;
    if (o.screenshotsDir && !capture(stepsRun, host::describeStep(step))) {
      return fail(report, kExitIo, writeError, out, err);
    }
  }

  Json finalShot;  // null unless asked for
  if (o.screenshot) {
    game.render(*frame);
    if (!host::writePng(*frame, *o.screenshot)) {
      return fail(report, kExitIo, "cannot write screenshot " + *o.screenshot, out, err);
    }
    finalShot = Json::string(*o.screenshot);
  }

  const GameSnapshot snapshot = game.snapshot();
  const bool ok = snapshot.screen != "error";
  if (!ok) {
    err << kProgram << ": the game ended on its error screen: " << snapshot.error << "\n";
  }
  report.set("ok", Json::boolean(ok));
  report.set("stepsRun", Json::number(static_cast<std::int64_t>(stepsRun)));
  report.set("snapshot", snapshotJson(snapshot));
  report.set("screenshot", std::move(finalShot));
  report.set("screenshots", std::move(shots));
  out << report.dump() << "\n";
  return ok ? kExitOk : kExitSoftFailure;
}

}  // namespace

RoleList roleIdsFromAdventureToml(std::string_view text) {
  RoleList result;
  toml::parse_result parsed = toml::parse(text);
  if (!parsed) {
    const auto& e = parsed.error();
    result.error = std::string(e.description()) + " (line " + std::to_string(e.source().begin.line) + ")";
    return result;
  }
  const toml::array* roles = parsed.table()["roles"].as_array();
  if (roles == nullptr || roles->empty()) {
    result.error = "no [[roles]] listed";
    return result;
  }
  for (std::size_t i = 0; i < roles->size(); ++i) {
    const toml::table* role = (*roles)[i].as_table();
    const std::optional<std::string> id = role ? (*role)["id"].value<std::string>() : std::nullopt;
    if (!id || id->empty()) {
      result.ids.clear();
      result.error = "role " + std::to_string(i + 1) + " has no id";
      return result;
    }
    result.ids.push_back(*id);
  }
  result.ok = true;
  return result;
}

int runHeadless(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
  Options options;
  bool help = false;
  const std::string problem = parseOptions(args, options, help);
  if (help) {
    out << kHelp;
    return kExitOk;
  }
  if (!problem.empty()) {
    return usageError(err, problem);
  }
  if (options.command == "walkthrough") {
    return runWalkthroughCommand(options, out, err);
  }
  return runPlayCommand(options, out, err);
}

}  // namespace tandem::headless

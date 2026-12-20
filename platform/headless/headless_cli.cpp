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

#include "compiling_storage.hpp"
#include "cue_report.hpp"
#include "host_storage.hpp"
#include "json.hpp"
#include "key_script.hpp"
#include "package_writer.hpp"
#include "png_writer.hpp"
#include "role_source.hpp"  // packageFileFor
#include "sha256.hpp"
#include "source_comparison.hpp"
#include "terminal_text.hpp"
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
                              [--compiled [--packages <root>]]
  tandem-headless play --content <root> (--adventure <dir> --role <id> | --library)
                       [--compiled] [--saves <dir>]
                       [--keys <script> | --keys-file <path>]
                       [--screenshot <out.png>] [--screenshots-dir <dir>]
  tandem-headless compile --content <root> --adventure <dir> --out <root>
  tandem-headless -h | --help

Commands:
  walkthrough  Play <dir>/walkthrough.toml through the engine for one role, or
               for every role listed in <dir>/adventure.toml, and report each.
               A role without a walkthrough section is skipped, which is not
               a failure.
  play         Start one role, feed it a key script and report the final game
               snapshot. Without --saves, saves go to a temporary directory
               that is removed afterwards, so every run starts fresh. Escape
               on a scene opens the in-game menu (screen "menu").
  compile      Compile every role of <dir> to its package, as the device's
               compiled-content firmware reads it, and stage <out>/<dir> for
               the card: adventure.toml as it is and one <stem>.tpk per role
               (no role TOML). All roles or nothing; <out>/<dir> must not
               exist. The report lists each role's sizes and the SHA-256 of
               its TOML and its package. The same content always gives the
               same bytes.

Options (an option's value may also be given as --option=value):
  --content <root>         directory holding adventures, e.g. content
  --adventure <dir>        adventure directory inside <root>, e.g. example
  --role <id>              role id from adventure.toml
  --library                play: start on the library of every adventure in
                           <root>; the key script chooses the adventure and
                           the role (not with --adventure or --role)
  --compiled               play: read each role from its package, compiled
                           fresh from the TOML (a folder from compile, with no
                           role TOML, plays as it is). walkthrough: also play
                           each walkthrough through the game from the TOML and
                           from the package, comparing screens and save bytes
                           after every step, and resumes along the way
  --packages <root>        walkthrough --compiled: the packages to compare are
                           the ones in <root> (compile's --out), not fresh
  --out <root>             compile: where to stage <dir>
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
valid. Logs and errors go to stderr. play's report lists the game's sound
cues in "cues", each with the step that made it (0: the start).

Exit codes:
  0  success: no walkthrough or comparison failed (skipped roles are fine),
     play ended on a non-error screen, or compile staged every role
  1  soft failure: a walkthrough or a comparison failed, play ended on the
     error screen, a role didn't compile, or the adventure could not be
     loaded to list its roles
  2  usage error, including a malformed key script
  3  missing dependency (reserved; the runner has none)
  5  I/O failure: the content root or key file is unreadable, a screenshot
     could not be written, or compile could not write its output
)";

struct Options {
  std::string command;
  bool library = false;
  bool compiled = false;
  std::optional<std::string> content;
  std::optional<std::string> adventure;
  std::optional<std::string> role;
  std::optional<std::string> saves;
  std::optional<std::string> keys;
  std::optional<std::string> keysFile;
  std::optional<std::string> screenshot;
  std::optional<std::string> screenshotsDir;
  std::optional<std::string> packages;
  std::optional<std::string> out;
};

struct OptionSpec {
  const char* name;
  std::optional<std::string> Options::*field;
  const char* onlyFor;  // the one command it applies to; nullptr: every command
};

const OptionSpec kOptionSpecs[] = {
    {"--content", &Options::content, nullptr},
    {"--adventure", &Options::adventure, nullptr},
    {"--role", &Options::role, nullptr},
    {"--saves", &Options::saves, "play"},
    {"--keys", &Options::keys, "play"},
    {"--keys-file", &Options::keysFile, "play"},
    {"--screenshot", &Options::screenshot, "play"},
    {"--screenshots-dir", &Options::screenshotsDir, "play"},
    {"--packages", &Options::packages, "walkthrough"},
    {"--out", &Options::out, "compile"},
};

bool isHelp(const std::string& arg) { return arg == "-h" || arg == "--help"; }

// Parses the arguments. Returns an empty string on success, otherwise the
// usage problem. Sets `help` when help was asked for anywhere.
std::string parseOptions(const std::vector<std::string>& args, Options& o, bool& help) {
  help = false;
  if (args.empty()) {
    return "missing command (walkthrough, play or compile)";
  }
  if (isHelp(args[0]) || args[0] == "help") {
    help = true;
    return {};
  }
  o.command = args[0];
  if (o.command != "walkthrough" && o.command != "play" && o.command != "compile") {
    return "unknown command '" + o.command + "' (expected walkthrough, play or compile)";
  }
  for (std::size_t i = 1; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (isHelp(arg)) {
      help = true;
      return {};
    }
    const std::size_t eq = arg.find('=');
    const std::string name = arg.substr(0, eq);
    if (name == "--library") {
      if (o.command != "play") {
        return "option --library applies to play only";
      }
      if (eq != std::string::npos) {
        return "option --library takes no value";
      }
      o.library = true;
      continue;
    }
    if (name == "--compiled") {
      if (o.command == "compile") {
        return "option --compiled applies to walkthrough and play";
      }
      if (eq != std::string::npos) {
        return "option --compiled takes no value";
      }
      o.compiled = true;
      continue;
    }
    const OptionSpec* spec = nullptr;
    for (const auto& candidate : kOptionSpecs) {
      if (name == candidate.name) {
        spec = &candidate;
      }
    }
    if (spec == nullptr) {
      return "unknown option '" + arg + "' for " + o.command;
    }
    if (spec->onlyFor != nullptr && o.command != spec->onlyFor) {
      return std::string("option ") + spec->name + " applies to " + spec->onlyFor + " only";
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
  if (o.library) {
    if (o.adventure || o.role) {
      return "--library chooses the adventure and the role with keys: drop --adventure and --role";
    }
  } else if (!o.adventure) {
    return "missing --adventure <dir>";
  }
  if (o.packages && !o.compiled) {
    return "--packages compares packages: add --compiled";
  }
  if (o.command == "compile") {
    if (o.role) {
      return "compile stages every role of the adventure: drop --role";
    }
    if (!o.out) {
      return "compile needs --out <root>";
    }
  }
  if (o.command == "play") {
    if (!o.role && !o.library) {
      return "play needs --role <id>";
    }
    if (o.keys && o.keysFile) {
      return "use --keys or --keys-file, not both";
    }
  }
  return {};
}

// Every stderr line goes through here: messages quote content (role ids,
// labels, the engine's errors), and content must not reach the terminal raw.
void logLine(std::ostream& err, const std::string& message) {
  err << kProgram << ": " << host::printableForTerminal(message) << "\n";
}

int usageError(std::ostream& err, const std::string& message) {
  logLine(err, "usage error: " + message);
  err << "Run '" << kProgram << " --help' for usage.\n";
  return kExitUsage;
}

Json baseReport(const Options& o) {
  Json report = Json::object();
  report.set("version", Json::number(1));
  report.set("command", Json::string(o.command));
  if (o.library) {
    report.set("library", Json::boolean(true));
  } else {
    report.set("adventure", Json::string(*o.adventure));
  }
  if (o.role) {
    report.set("role", Json::string(*o.role));
  }
  if (o.compiled) {
    report.set("compiled", Json::boolean(true));
  }
  report.set("ok", Json::boolean(false));
  return report;
}

// Reports a failure after the arguments were accepted: a JSON object with the
// error on stdout, and the error on stderr.
int fail(Json report, int code, const std::string& message, std::ostream& out, std::ostream& err) {
  logLine(err, "error: " + message);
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
    // The engine lists the roles, so the runner never parses content itself.
    std::string error;
    if (!adventureRoleIds(content, *o.adventure, roles, error)) {
      return fail(report, kExitSoftFailure, "cannot list the roles: " + error, out, err);
    }
  }

  // The packages to compare: fresh from the TOML, or a staged folder.
  std::unique_ptr<Storage> packages;
  if (o.compiled) {
    if (o.packages) {
      if (!isDirectory(*o.packages)) {
        return fail(report, kExitIo, "packages root is not a directory: " + *o.packages, out, err);
      }
      packages = std::make_unique<host::HostStorage>(*o.packages);
    } else {
      packages = std::make_unique<host::CompilingStorage>(content);
    }
  }

  bool noneFailed = true;
  // A staged folder is what was compiled when it was staged: the TOML may
  // have changed since. Its files must be what the TOML compiles to now, or
  // the comparison would vouch for other content than the folder holds.
  std::unique_ptr<host::CompilingStorage> fresh;
  if (o.packages) {
    fresh = std::make_unique<host::CompilingStorage>(content);
    const std::string manifest = *o.adventure + "/adventure.toml";
    const ReadResult a = content.read(manifest, detail::kMaxAdventureFileBytes);
    const ReadResult b = packages->read(manifest, detail::kMaxAdventureFileBytes);
    if (!b.ok() || b.data != a.data) {
      noneFailed = false;
      report.set("stagedAdventureToml", Json::string(b.ok() ? "differs" : "missing"));
      logLine(err, "the staged adventure.toml isn't the content's: compile again");
    } else {
      report.set("stagedAdventureToml", Json::string("same"));
    }
  }
  Json results = Json::array();
  for (const auto& role : roles) {
    // With --compiled, under the compiler's limits: a role over the TOML
    // path's is played on the device from its package only.
    const WalkthroughResult r =
        o.compiled ? runWalkthrough(content, *o.adventure, role, detail::kMaxCompiledRoleFileBytes,
                                    detail::kMaxCompiledRoleValues)
                   : runWalkthrough(content, *o.adventure, role);
    // A role without a walkthrough section is skipped: not run, not failed.
    noneFailed = noneFailed && (r.passed || r.skipped);
    Json entry = Json::object();
    entry.set("role", Json::string(role));
    entry.set("passed", Json::boolean(r.passed));
    entry.set("skipped", Json::boolean(r.skipped));
    entry.set("stepsRun", Json::number(static_cast<std::int64_t>(r.stepsRun)));
    entry.set("message", Json::string(r.message));
    if (r.passed) {
      logLine(err, role + ": passed (" + std::to_string(r.stepsRun) + " steps)");
    } else if (r.skipped) {
      logLine(err, role + ": skipped" + (r.message.empty() ? std::string() : ": " + r.message));
    } else {
      logLine(err, role + ": FAILED after " + std::to_string(r.stepsRun) + " steps: " + r.message);
    }
    if (packages) {
      const host::SourceComparison c = host::compareSources(content, *packages, *o.adventure, role);
      noneFailed = noneFailed && (c.passed || c.skipped);
      Json compiled = Json::object();
      if (fresh) {
        // The role's package, as staged and as the TOML compiles now.
        std::string file;
        std::string error;
        detail::Adventure adventure;
        if (detail::loadAdventure(content, *o.adventure, adventure, error)) {
          const int i = adventure.findRole(role);
          file = i < 0 ? std::string() : detail::packageFileFor(adventure.roles[static_cast<std::size_t>(i)].file);
        }
        const std::string path = *o.adventure + "/" + file;
        const ReadResult staged = packages->read(path, detail::kMaxPackageBytes);
        const ReadResult now = fresh->read(path, detail::kMaxPackageBytes);
        const char* state = !staged.ok() ? "missing" : (now.ok() && now.data == staged.data ? "same" : "differs");
        compiled.set("staged", Json::string(state));
        if (std::string(state) != "same") {
          noneFailed = false;
          logLine(err, role + ": the staged " + file + " isn't what the TOML compiles to now: compile again");
        }
      }
      compiled.set("passed", Json::boolean(c.passed));
      compiled.set("skipped", Json::boolean(c.skipped));
      compiled.set("packageOnly", Json::boolean(c.packageOnly));
      compiled.set("stepsRun", Json::number(static_cast<std::int64_t>(c.stepsRun)));
      compiled.set("savesCompared", Json::number(static_cast<std::int64_t>(c.savesCompared)));
      compiled.set("resumesCompared", Json::number(static_cast<std::int64_t>(c.resumesCompared)));
      compiled.set("message", Json::string(c.message));
      entry.set("compiled", std::move(compiled));
      if (c.passed && c.packageOnly) {
        logLine(err, role + ": over the TOML path's limits; the package plays as the rules do (" +
                         std::to_string(c.resumesCompared) + " resumes checked, no TOML Game to compare)");
      } else if (c.passed) {
        logLine(err, role + ": the package plays the same (" + std::to_string(c.savesCompared) + " saves, " +
                         std::to_string(c.resumesCompared) + " resumes compared)");
      } else if (!c.skipped) {
        logLine(err, role + ": the package FAILED the comparison: " + c.message);
      }
    }
    results.push(std::move(entry));
  }
  report.set("ok", Json::boolean(noneFailed));
  report.set("roles", std::move(results));
  out << report.dump() << "\n";
  return noneFailed ? kExitOk : kExitSoftFailure;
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
  j.set("adventureDir", Json::string(s.adventureDir));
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

  host::HostStorage disk(*o.content);
  // --compiled: each role's package is compiled fresh from its TOML on
  // every read, so a play never sees a stale package; a folder from
  // compile, with no role TOML, is read as it is.
  host::CompilingStorage compiling(disk);
  Storage& content = o.compiled ? static_cast<Storage&>(compiling) : disk;
  host::HostStorage saves(savesRoot);
  // 64,800 bytes: on the heap, as the framebuffer contract asks.
  auto frame = std::make_unique<Framebuffer>();
  Game::Options options = o.library ? Game::Options{"", "", true} : Game::Options{*o.adventure, *o.role};
  options.compiledRoles = o.compiled;
  Game game(content, saves, options);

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
  Json cues = Json::array();
  appendCues(game, 0, cues);
  std::size_t stepsRun = 0;
  for (const auto& step : script.steps) {
    if (step.kind == host::ScriptStep::Kind::Wait) {
      game.tick(step.waitMs);
    } else {
      game.handleKey(step.key);
    }
    ++stepsRun;
    appendCues(game, stepsRun, cues);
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
    logLine(err, "the game ended on its error screen: " + snapshot.error);
    if (o.compiled && !compiling.lastError().empty()) {
      logLine(err, "the compiler: " + compiling.lastError());
      report.set("compileError", Json::string(compiling.lastError()));
    }
  }
  report.set("ok", Json::boolean(ok));
  report.set("stepsRun", Json::number(static_cast<std::int64_t>(stepsRun)));
  report.set("snapshot", snapshotJson(snapshot));
  report.set("screenshot", std::move(finalShot));
  report.set("screenshots", std::move(shots));
  report.set("cues", std::move(cues));
  out << report.dump() << "\n";
  return ok ? kExitOk : kExitSoftFailure;
}

bool writeFile(const fs::path& path, const std::string& data) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.close();
  return static_cast<bool>(out);
}

int runCompileCommand(const Options& o, std::ostream& out, std::ostream& err) {
  Json report = baseReport(o);
  if (!isDirectory(*o.content)) {
    return fail(report, kExitIo, "content root is not a directory: " + *o.content, out, err);
  }
  const fs::path target = fs::path(*o.out) / *o.adventure;
  std::error_code ec;
  if (fs::exists(target, ec) || ec) {
    return usageError(err, target.string() + " exists: compile stages into a new folder");
  }
  host::HostStorage content(*o.content);
  std::string adventureToml;
  std::vector<host::CompiledRole> roles;
  std::string error;
  if (!host::compileAdventure(content, *o.adventure, adventureToml, roles, error)) {
    return fail(report, kExitSoftFailure, error, out, err);
  }
  if (!fs::create_directories(target, ec) || ec) {
    return fail(report, kExitIo, "cannot create " + target.string(), out, err);
  }
  // All or nothing, as the compile is: a folder with only some of the
  // packages would stage some roles and leave the others' old packages.
  // The folder is new (checked above), so removing it removes only this.
  auto abandon = [&](const fs::path& file) {
    std::error_code ignored;
    fs::remove_all(target, ignored);
    return fail(report, kExitIo, "cannot write " + file.string() + "; nothing was staged", out, err);
  };
  if (!writeFile(target / "adventure.toml", adventureToml)) {
    return abandon(target / "adventure.toml");
  }
  Json list = Json::array();
  for (const host::CompiledRole& r : roles) {
    if (!writeFile(target / r.packageFile, r.package)) {
      return abandon(target / r.packageFile);
    }
    Json entry = Json::object();
    entry.set("role", Json::string(r.id));
    entry.set("source", Json::string(r.sourceFile));
    entry.set("sourceBytes", Json::number(static_cast<std::int64_t>(r.source.size())));
    entry.set("sourceSha256", Json::string(host::sha256Hex(r.source)));
    entry.set("package", Json::string(r.packageFile));
    entry.set("packageBytes", Json::number(static_cast<std::int64_t>(r.package.size())));
    entry.set("packageSha256", Json::string(host::sha256Hex(r.package)));
    entry.set("globalBytes", Json::number(static_cast<std::int64_t>(r.stats.globalBytes)));
    entry.set("largestChunkBytes", Json::number(static_cast<std::int64_t>(r.stats.largestChunk)));
    entry.set("scenes", Json::number(static_cast<std::int64_t>(r.stats.scenes)));
    entry.set("items", Json::number(static_cast<std::int64_t>(r.stats.items)));
    entry.set("flags", Json::number(static_cast<std::int64_t>(r.stats.flags)));
    entry.set("worstCaseSaveRecordBytes", Json::number(static_cast<std::int64_t>(r.stats.saveRecordBytes)));
    list.push(std::move(entry));
    logLine(err, r.id + ": " + std::to_string(r.source.size()) + " B of TOML -> " + r.packageFile + ", " +
                     std::to_string(r.package.size()) + " B");
  }
  report.set("ok", Json::boolean(true));
  report.set("out", Json::string(target.string()));
  report.set("adventureSha256", Json::string(host::sha256Hex(adventureToml)));
  report.set("packageLimitBytes", Json::number(static_cast<std::int64_t>(detail::kMaxPackageBytes)));
  report.set("roles", std::move(list));
  out << report.dump() << "\n";
  return kExitOk;
}

}  // namespace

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
  if (options.command == "compile") {
    return runCompileCommand(options, out, err);
  }
  return runPlayCommand(options, out, err);
}

}  // namespace tandem::headless

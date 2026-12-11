#include "cue_audition.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>

#include "json.hpp"
#include "tandem/cue.hpp"
#include "tandem/sound.hpp"
#include "terminal_text.hpp"
#include "wav_writer.hpp"

namespace tandem::headless {

namespace {

constexpr const char* kProgram = "tandem-cues";

constexpr const char* kHelp = R"(tandem-cues: write each of the engine's cue sounds as a WAV file.

Usage:
  tandem-cues --out-dir <dir> [--level quiet|normal|loud] [--rate <hz>]
  tandem-cues -h | --help

Writes <dir>/<cue>.wav (16-bit mono PCM) for every cue the engine makes:
reveal, keystroke, move, select, back, accepted, rejected, ending, problem.
These are exactly the samples the simulator plays (CueVoice). To change a
sound, edit its recipe in engine/src/sound.cpp, listen again, and update its
golden hash in engine/tests/test_sound.cpp (reported here at the defaults).

Options (an option's value may also be given as --option=value):
  --out-dir <dir>  where to write the files (created as needed)
  --level <name>   quiet, normal or loud (default: normal)
  --rate <hz>      sample rate, 8000 to 96000 (default: 48000)

Output: one JSON object with "version": 1 on stdout: for each cue its name,
length in samples, file and the FNV-1a 64-bit hash of its samples.

Exit codes:
  0  success
  2  usage error
  5  I/O failure: a file could not be written
)";

struct Options {
  std::string outDir;
  SoundLevel level = SoundLevel::Normal;
  std::string levelName = "normal";
  std::uint32_t rate = CueVoice::kDefaultSampleRate;
};

std::optional<SoundLevel> levelNamed(const std::string& name) {
  if (name == "quiet") {
    return SoundLevel::Quiet;
  }
  if (name == "normal") {
    return SoundLevel::Normal;
  }
  if (name == "loud") {
    return SoundLevel::Loud;
  }
  return std::nullopt;
}

std::optional<std::uint32_t> rateFrom(const std::string& text) {
  if (text.empty() || text.size() > 6) {
    return std::nullopt;
  }
  std::uint32_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') {
      return std::nullopt;
    }
    value = value * 10 + static_cast<std::uint32_t>(c - '0');
  }
  if (value < CueVoice::kMinSampleRate || value > CueVoice::kMaxSampleRate) {
    return std::nullopt;
  }
  return value;
}

// Empty on success, otherwise the usage problem. Sets `help` if asked.
std::string parse(const std::vector<std::string>& args, Options& o, bool& help) {
  help = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (arg == "-h" || arg == "--help") {
      help = true;
      return {};
    }
    const std::size_t eq = arg.find('=');
    const std::string name = arg.substr(0, eq);
    if (name != "--out-dir" && name != "--level" && name != "--rate") {
      return "unknown option '" + arg + "'";
    }
    std::string value;
    if (eq != std::string::npos) {
      value = arg.substr(eq + 1);
    } else {
      if (i + 1 >= args.size() || args[i + 1].rfind("--", 0) == 0) {
        return "option " + name + " needs a value";
      }
      value = args[++i];
    }
    if (value.empty()) {
      return "option " + name + " needs a non-empty value";
    }
    if (name == "--out-dir") {
      o.outDir = value;
    } else if (name == "--level") {
      const auto level = levelNamed(value);
      if (!level) {
        return "--level must be quiet, normal or loud, not '" + value + "'";
      }
      o.level = *level;
      o.levelName = value;
    } else {
      const auto rate = rateFrom(value);
      if (!rate) {
        return "--rate must be a whole number from 8000 to 96000, not '" + value + "'";
      }
      o.rate = *rate;
    }
  }
  if (o.outDir.empty()) {
    return "missing --out-dir <dir>";
  }
  return {};
}

std::string fnv1a64(const std::vector<std::int16_t>& samples) {
  std::uint64_t h = 1469598103934665603ULL;
  for (const std::int16_t s : samples) {
    const auto u = static_cast<std::uint16_t>(s);
    for (const unsigned byte : {u & 0xFFu, static_cast<unsigned>(u >> 8)}) {
      h ^= byte;
      h *= 1099511628211ULL;
    }
  }
  char text[19];
  std::snprintf(text, sizeof text, "0x%016llx", static_cast<unsigned long long>(h));
  return text;
}

void logLine(std::ostream& err, const std::string& message) {
  err << kProgram << ": " << host::printableForTerminal(message) << "\n";
}

}  // namespace

int runCueAudition(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
  Options o;
  bool help = false;
  const std::string problem = parse(args, o, help);
  if (help) {
    out << kHelp;
    return 0;
  }
  if (!problem.empty()) {
    logLine(err, "usage error: " + problem);
    err << "Run '" << kProgram << " --help' for usage.\n";
    return 2;
  }

  Json report = Json::object();
  report.set("version", Json::number(1));
  report.set("command", Json::string("cues"));
  report.set("rate", Json::number(o.rate));
  report.set("level", Json::string(o.levelName));
  Json cues = Json::array();
  for (std::size_t i = 0; i < kCueCount; ++i) {
    const auto cue = static_cast<Cue>(i);
    CueVoice voice(o.rate, o.level);
    voice.start(cue);
    std::vector<std::int16_t> samples(cueLength(cue, o.rate));
    voice.render(samples.data(), samples.size());
    const std::filesystem::path path = std::filesystem::path(o.outDir) / (std::string(cueName(cue)) + ".wav");
    if (!host::writeWav(samples.data(), samples.size(), o.rate, path)) {
      const std::string message = "cannot write " + path.string();
      logLine(err, "error: " + message);
      report.set("ok", Json::boolean(false));
      report.set("error", Json::string(message));
      out << report.dump() << "\n";
      return 5;
    }
    Json entry = Json::object();
    entry.set("cue", Json::string(cueName(cue)));
    entry.set("samples", Json::number(static_cast<std::int64_t>(samples.size())));
    entry.set("fnv1a64", Json::string(fnv1a64(samples)));
    entry.set("path", Json::string(path.string()));
    cues.push(std::move(entry));
  }
  report.set("ok", Json::boolean(true));
  report.set("cues", std::move(cues));
  out << report.dump() << "\n";
  logLine(err, "wrote " + std::to_string(kCueCount) + " files to " + o.outDir);
  return 0;
}

}  // namespace tandem::headless

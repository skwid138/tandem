// tandem-cues: writes every cue's sound as a WAV file, for listening.

#include <doctest.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "cue_audition.hpp"
#include "tandem/cue.hpp"
#include "tandem/sound.hpp"

namespace fs = std::filesystem;
using tandem::headless::runCueAudition;

namespace {

struct Run {
  int code = -1;
  std::string out;
  std::string err;
};

Run run(const std::vector<std::string>& args) {
  std::ostringstream out;
  std::ostringstream err;
  Run r;
  r.code = runCueAudition(args, out, err);
  r.out = out.str();
  r.err = err.str();
  return r;
}

struct TempDir {
  fs::path path;
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("tandem-cues-test-" + std::to_string(stamp));
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool contains(const std::string& haystack, const std::string& needle) {
  return haystack.find(needle) != std::string::npos;
}

std::string fnvOfBytes(const std::string& bytes) {
  std::uint64_t h = 1469598103934665603ULL;
  for (const char c : bytes) {
    h ^= static_cast<std::uint8_t>(c);
    h *= 1099511628211ULL;
  }
  char text[19];
  std::snprintf(text, sizeof text, "0x%016llx", static_cast<unsigned long long>(h));
  return text;
}

}  // namespace

TEST_CASE("tandem-cues writes one WAV per cue and reports each with its hash") {
  TempDir dir;
  const Run r = run({"--out-dir", dir.path.string()});
  REQUIRE(r.code == 0);
  CHECK(contains(r.out, "\"version\": 1"));
  CHECK(contains(r.out, "\"rate\": 48000"));
  CHECK(contains(r.out, "\"level\": \"normal\""));
  for (std::size_t i = 0; i < tandem::kCueCount; ++i) {
    const auto cue = static_cast<tandem::Cue>(i);
    const std::string name = tandem::cueName(cue);
    INFO(name);
    const std::string wav = readAll(dir.path / (name + ".wav"));
    const std::size_t samples = tandem::cueLength(cue, 48000);
    REQUIRE(wav.size() == 44 + 2 * samples);
    CHECK(contains(r.out, "\"cue\": \"" + name + "\""));
    CHECK(contains(r.out, "\"samples\": " + std::to_string(samples)));
    // The hash is over the samples' bytes: the one test_sound.cpp pins.
    CHECK(contains(r.out, "\"fnv1a64\": \"" + fnvOfBytes(wav.substr(44)) + "\""));
  }
}

TEST_CASE("tandem-cues takes a level and a rate") {
  TempDir dir;
  const Run r = run({"--out-dir=" + dir.path.string(), "--level", "loud", "--rate", "16000"});
  REQUIRE(r.code == 0);
  CHECK(contains(r.out, "\"rate\": 16000"));
  CHECK(contains(r.out, "\"level\": \"loud\""));
  const std::string wav = readAll(dir.path / "move.wav");
  CHECK(wav.size() == 44 + 2 * tandem::cueLength(tandem::Cue::Move, 16000));
}

TEST_CASE("tandem-cues usage errors exit 2 without JSON") {
  for (const auto& args : std::vector<std::vector<std::string>>{
           {},
           {"--out-dir"},
           {"--out-dir", ""},
           {"--out-dir", "x", "--level", "off"},
           {"--out-dir", "x", "--level", "medium"},
           {"--out-dir", "x", "--rate", "7999"},
           {"--out-dir", "x", "--rate", "96001"},
           {"--out-dir", "x", "--rate", "48k"},
           {"--out-dir", "x", "--bogus", "1"},
       }) {
    const Run r = run(args);
    CHECK(r.code == 2);
    CHECK(r.out.empty());
    CHECK(contains(r.err, "usage error"));
  }
  const Run help = run({"--help"});
  CHECK(help.code == 0);
  CHECK(contains(help.out, "Usage:"));
}

TEST_CASE("tandem-cues reports an output directory it can't use with exit 5") {
  TempDir dir;
  fs::create_directories(dir.path);
  std::ofstream(dir.path / "file") << "x";
  const Run r = run({"--out-dir", (dir.path / "file").string()});
  CHECK(r.code == 5);
  CHECK(contains(r.out, "\"ok\": false"));
  CHECK(contains(r.err, "error"));
}

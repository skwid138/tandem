#include <doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "headless_cli.hpp"

namespace fs = std::filesystem;
using tandem::headless::roleIdsFromAdventureToml;
using tandem::headless::runHeadless;

namespace {

const fs::path kExampleContent = fs::path(TANDEM_SOURCE_DIR) / "content";

struct Run {
  int code = -1;
  std::string out;
  std::string err;
};

Run run(const std::vector<std::string>& args) {
  std::ostringstream out;
  std::ostringstream err;
  Run r;
  r.code = runHeadless(args, out, err);
  r.out = out.str();
  r.err = err.str();
  return r;
}

bool contains(const std::string& haystack, const std::string& needle) {
  return haystack.find(needle) != std::string::npos;
}

struct TempDir {
  fs::path path;
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("tandem-headless-test-" + std::to_string(stamp));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  void write(const std::string& relative, const std::string& text) const {
    fs::create_directories((path / relative).parent_path());
    std::ofstream(path / relative, std::ios::binary) << text;
  }
};

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool looksLikePng240x135(const fs::path& p) {
  const std::string png = readAll(p);
  // Signature, then the IHDR chunk with width 240 (0xF0) and height 135 (0x87).
  return png.size() > 24 && png.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0 && png.compare(12, 4, "IHDR") == 0 &&
         png.compare(16, 8, std::string("\0\0\0\xF0\0\0\0\x87", 8)) == 0;
}

// A two-role adventure with no walkthrough file: its walkthroughs fail with
// any engine, which makes it a stable fixture for the failure path.
void writeAdventureWithoutWalkthrough(const TempDir& dir) {
  dir.write("adv/adventure.toml",
            "format = 1\nid = \"adv\"\ntitle = \"Fixture\"\n"
            "[[roles]]\nid = \"first\"\nname = \"First\"\ndescription = \"One.\"\nstart = \"a\"\nfile = \"first.toml\"\n"
            "[[roles]]\nid = \"second\"\nname = \"Second\"\ndescription = \"Two.\"\nstart = \"a\"\nfile = \"second.toml\"\n");
  const char* role = "[scenes.a]\ntitle = \"A\"\ntext = \"End.\"\nending = true\n";
  dir.write("adv/first.toml", role);
  dir.write("adv/second.toml", role);
}

}  // namespace

TEST_CASE("help goes to stdout and exits 0") {
  for (const auto& args : std::vector<std::vector<std::string>>{
           {"--help"}, {"-h"}, {"help"}, {"play", "--help"}, {"walkthrough", "--content", "x", "-h"}}) {
    const Run r = run(args);
    CHECK(r.code == 0);
    CHECK(contains(r.out, "Usage:"));
    CHECK(contains(r.out, "Exit codes:"));
    CHECK(r.err.empty());
  }
}

TEST_CASE("usage errors exit 2 with a message on stderr and nothing on stdout") {
  const std::string c = kExampleContent.string();
  const std::vector<std::vector<std::string>> cases = {
      {},
      {"fly"},
      {"walkthrough"},
      {"walkthrough", "--content", c},
      {"walkthrough", "--adventure", "example"},
      {"walkthrough", "--content", c, "--adventure", "example", "--bogus", "1"},
      {"walkthrough", "--content", c, "--adventure", "example", "--keys", "enter"},
      {"walkthrough", "--content", c, "--adventure", "example", "--screenshot", "x.png"},
      {"walkthrough", "--content"},
      {"walkthrough", "--content", "--adventure", "example"},
      {"walkthrough", "--content=", "--adventure", "example"},
      {"play", "--content", c, "--adventure", "example"},
      {"play", "--content", c, "--adventure", "example", "--role", "archivist", "--keys", "enter", "--keys-file",
       "k.txt"},
      {"play", "--content", c, "--adventure", "example", "--role", "archivist", "--keys", "enter jump"},
  };
  for (const auto& args : cases) {
    CAPTURE(args.size());
    const Run r = run(args);
    CHECK(r.code == 2);
    CHECK(r.out.empty());
    CHECK(contains(r.err, "usage error"));
  }
}

TEST_CASE("an option followed by another option has forgotten its value") {
  // Without that rule "--adventure=example" would become the content root.
  const Run r = run({"walkthrough", "--content", "--adventure=example"});
  CHECK(r.code == 2);
  CHECK(contains(r.err, "option --content needs a value"));
}

TEST_CASE("a malformed key script is a usage error that names the position") {
  const Run r = run({"play", "--content", kExampleContent.string(), "--adventure", "example", "--role", "archivist",
                     "--keys", "enter \"type:oops"});
  CHECK(r.code == 2);
  CHECK(contains(r.err, "key script: line 1, column 7: unterminated quote"));
}

TEST_CASE("a missing content root is an I/O failure, reported as JSON too") {
  const Run r = run({"walkthrough", "--content=/nonexistent/tandem-content", "--adventure=example"});
  CHECK(r.code == 5);
  CHECK(contains(r.out, "\"version\": 1"));
  CHECK(contains(r.out, "\"ok\": false"));
  CHECK(contains(r.out, "\"error\": \"content root is not a directory"));
  CHECK(contains(r.err, "content root is not a directory"));

  const Run p = run({"play", "--content", "/nonexistent/tandem-content", "--adventure", "example", "--role", "x"});
  CHECK(p.code == 5);
}

TEST_CASE("walkthrough without --role needs a readable adventure.toml") {
  TempDir dir;
  const Run missing = run({"walkthrough", "--content", dir.path.string(), "--adventure", "nope"});
  CHECK(missing.code == 5);
  CHECK(contains(missing.out, "cannot read"));

  dir.write("broken/adventure.toml", "format = = 1\n");
  const Run broken = run({"walkthrough", "--content", dir.path.string(), "--adventure", "broken"});
  CHECK(broken.code == 1);
  CHECK(contains(broken.out, "broken/adventure.toml: "));

  dir.write("empty/adventure.toml", "format = 1\n");
  const Run empty = run({"walkthrough", "--content", dir.path.string(), "--adventure", "empty"});
  CHECK(empty.code == 1);
  CHECK(contains(empty.out, "no [[roles]] listed"));
}

TEST_CASE("role ids come from adventure.toml in file order") {
  const auto example = roleIdsFromAdventureToml(readAll(kExampleContent / "example" / "adventure.toml"));
  REQUIRE(example.ok);
  CHECK(example.ids == std::vector<std::string>{"archivist", "gardener"});

  const auto noId = roleIdsFromAdventureToml("[[roles]]\nid = \"a\"\n[[roles]]\nname = \"B\"\n");
  CHECK_FALSE(noId.ok);
  CHECK(noId.ids.empty());
  CHECK(noId.error == "role 2 has no id");

  CHECK_FALSE(roleIdsFromAdventureToml("roles = \"not an array\"\n").ok);
  CHECK_FALSE(roleIdsFromAdventureToml("[[roles]]\nid = 7\n").ok);
  const auto bad = roleIdsFromAdventureToml("x = [\n");
  CHECK_FALSE(bad.ok);
  CHECK(contains(bad.error, "(line "));
}

TEST_CASE("a failing walkthrough exits 1 and reports every role") {
  TempDir dir;
  writeAdventureWithoutWalkthrough(dir);
  const Run r = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv"});
  CHECK(r.code == 1);
  CHECK(contains(r.out, "\"version\": 1"));
  CHECK(contains(r.out, "\"command\": \"walkthrough\""));
  CHECK(contains(r.out, "\"ok\": false"));
  const auto first = r.out.find("\"role\": \"first\"");
  const auto second = r.out.find("\"role\": \"second\"");
  CHECK(first != std::string::npos);
  CHECK(second != std::string::npos);
  CHECK(first < second);
  CHECK_FALSE(contains(r.out, "\"passed\": true"));
  CHECK_FALSE(contains(r.out, "\"message\": \"\""));
  CHECK(contains(r.err, "first: FAILED"));
  CHECK(contains(r.err, "second: FAILED"));
}

TEST_CASE("walkthrough --role runs only that role") {
  TempDir dir;
  writeAdventureWithoutWalkthrough(dir);
  const Run r = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--role", "second"});
  CHECK(r.code == 1);
  CHECK(contains(r.out, "\"role\": \"second\""));
  CHECK_FALSE(contains(r.out, "\"role\": \"first\""));
}

TEST_CASE("the example walkthrough's exit code agrees with its report") {
  const Run r = run({"walkthrough", "--content", kExampleContent.string(), "--adventure", "example"});
  CHECK(contains(r.out, "\"role\": \"archivist\""));
  CHECK(contains(r.out, "\"role\": \"gardener\""));
  const bool ok = contains(r.out, "\"ok\": true");
  CHECK(r.code == (ok ? 0 : 1));
}

TEST_CASE("play reports the final snapshot and writes the screenshots it was asked for") {
  TempDir dir;
  const fs::path shots = dir.path / "shots";
  const fs::path final = dir.path / "final" / "end.png";
  const fs::path saves = dir.path / "saves";
  dir.write("saves/keep.txt", "the runner must not delete --saves");
  dir.write("keys.txt","# a key file\nwait:10000 type:1 enter\n\"type:a b\" esc\n");
  const Run r = run({"play", "--content", kExampleContent.string(), "--adventure", "example", "--role", "archivist",
                     "--saves", saves.string(), "--keys-file", (dir.path / "keys.txt").string(), "--screenshots-dir",
                     shots.string(), "--screenshot", final.string()});
  CHECK(contains(r.out, "\"version\": 1"));
  CHECK(contains(r.out, "\"command\": \"play\""));
  CHECK(contains(r.out, "\"stepsRun\": 7"));
  CHECK(contains(r.out, "\"snapshot\": {"));
  CHECK(contains(r.out, "\"screen\": "));
  const bool errorScreen = contains(r.out, "\"screen\": \"error\"");
  CHECK(r.code == (errorScreen ? 1 : 0));
  CHECK(contains(r.out, "\"ok\": " + std::string(errorScreen ? "false" : "true")));

  // The start, then one per step: wait, '1', enter, 'a', ' ', 'b', esc.
  for (std::size_t i = 0; i <= 7; ++i) {
    char name[32];
    std::snprintf(name, sizeof name, "step-%04zu.png", i);
    CHECK_MESSAGE(looksLikePng240x135(shots / name), name);
  }
  CHECK_FALSE(fs::exists(shots / "step-0008.png"));
  CHECK(contains(r.out, "\"input\": \"start\""));
  CHECK(contains(r.out, "\"input\": \"type:\\\" \\\"\""));
  CHECK(looksLikePng240x135(final));
  CHECK(contains(r.out, "\"screenshot\": \"" + final.string() + "\""));
  // Only a temporary saves directory is removed, never --saves.
  CHECK(fs::exists(saves / "keep.txt"));
}

TEST_CASE("play without screenshots reports null and an empty list") {
  const Run r = run({"play", "--content", kExampleContent.string(), "--adventure", "example", "--role", "gardener"});
  CHECK(contains(r.out, "\"stepsRun\": 0"));
  CHECK(contains(r.out, "\"screenshot\": null"));
  CHECK(contains(r.out, "\"screenshots\": []"));
}

TEST_CASE("play reports I/O failures with exit 5") {
  TempDir dir;
  const std::string c = kExampleContent.string();
  const Run noKeys = run({"play", "--content", c, "--adventure", "example", "--role", "archivist", "--keys-file",
                          (dir.path / "missing.txt").string()});
  CHECK(noKeys.code == 5);
  CHECK(contains(noKeys.out, "cannot read key file"));

  dir.write("blocker", "a file where a directory should be");
  const Run badShot = run({"play", "--content", c, "--adventure", "example", "--role", "archivist", "--screenshot",
                           (dir.path / "blocker" / "x.png").string()});
  CHECK(badShot.code == 5);
  CHECK(contains(badShot.out, "cannot write screenshot"));

  const Run badDir = run({"play", "--content", c, "--adventure", "example", "--role", "archivist",
                          "--screenshots-dir", (dir.path / "blocker").string()});
  CHECK(badDir.code == 5);
  CHECK(contains(badDir.err, "cannot write screenshot"));
}

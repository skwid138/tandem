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

// A two-role adventure: "first" has a walkthrough section that fails at
// step 1 unless `firstPasses`; "second" has none and is skipped.
void writeFixture(const TempDir& dir, bool firstPasses) {
  dir.write("adv/adventure.toml",
            "format = 1\nid = \"adv\"\ntitle = \"Fixture\"\n"
            "[[roles]]\nid = \"first\"\nname = \"First\"\ndescription = \"One.\"\nstart = \"a\"\nfile = \"first.toml\"\n"
            "[[roles]]\nid = \"second\"\nname = \"Second\"\ndescription = \"Two.\"\nstart = \"a\"\nfile = \"second.toml\"\n");
  const char* role =
      "[scenes.a]\ntitle = \"A\"\ntext = \"Start.\"\n"
      "[[scenes.a.actions]]\nlabel = \"Go on\"\ngoto = \"b\"\n"
      "[scenes.b]\ntitle = \"B\"\ntext = \"The end.\"\nending = true\n";
  dir.write("adv/first.toml", role);
  dir.write("adv/second.toml", role);
  dir.write("adv/walkthrough.toml", std::string("[roles.first]\nsteps = [ { choose = \"") +
                                        (firstPasses ? "Go on" : "Go back") + "\" } ]\nend_scene = \"b\"\n");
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
      {"compile", "--content", c, "--adventure", "example"},
      {"compile", "--content", c, "--adventure", "example", "--out", "o", "--role", "archivist"},
      {"compile", "--content", c, "--adventure", "example", "--out", "o", "--compiled"},
      {"play", "--content", c, "--adventure", "example", "--role", "archivist", "--out", "o"},
      {"walkthrough", "--content", c, "--adventure", "example", "--packages", "p"},
      {"play", "--content", c, "--adventure", "example", "--role", "archivist", "--compiled", "--packages", "p"},
      {"walkthrough", "--content", c, "--adventure", "example", "--compiled=yes"},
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

TEST_CASE("walkthrough without --role needs an adventure the engine can load") {
  TempDir dir;
  const Run missing = run({"walkthrough", "--content", dir.path.string(), "--adventure", "nope"});
  CHECK(missing.code == 1);
  CHECK(contains(missing.out, "\"error\": \"cannot list the roles: "));
  CHECK(contains(missing.err, "cannot list the roles"));

  dir.write("broken/adventure.toml", "format = = 1\n");
  const Run broken = run({"walkthrough", "--content", dir.path.string(), "--adventure", "broken"});
  CHECK(broken.code == 1);
  CHECK(contains(broken.out, "cannot list the roles"));

  dir.write("empty/adventure.toml", "format = 1\n");
  const Run empty = run({"walkthrough", "--content", dir.path.string(), "--adventure", "empty"});
  CHECK(empty.code == 1);
}

TEST_CASE("a failing walkthrough exits 1; a role without a section is skipped") {
  TempDir dir;
  writeFixture(dir, false);
  const Run r = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv"});
  CHECK(r.code == 1);
  CHECK(contains(r.out, "\"version\": 1"));
  CHECK(contains(r.out, "\"command\": \"walkthrough\""));
  CHECK(contains(r.out, "\"ok\": false"));
  const auto first = r.out.find("\"role\": \"first\"");
  const auto second = r.out.find("\"role\": \"second\"");
  REQUIRE(first != std::string::npos);
  REQUIRE(second != std::string::npos);
  CHECK(first < second);
  const std::string firstEntry = r.out.substr(first, second - first);
  const std::string secondEntry = r.out.substr(second);
  CHECK(contains(firstEntry, "\"passed\": false"));
  CHECK(contains(firstEntry, "\"skipped\": false"));
  CHECK(contains(firstEntry, "Go back"));
  CHECK(contains(secondEntry, "\"passed\": false"));
  CHECK(contains(secondEntry, "\"skipped\": true"));
  CHECK(contains(r.err, "first: FAILED after"));
  CHECK(contains(r.err, "second: skipped"));
}

TEST_CASE("passed and skipped roles together are a success") {
  TempDir dir;
  writeFixture(dir, true);
  const Run r = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv"});
  CHECK(r.code == 0);
  CHECK(contains(r.out, "\"ok\": true"));
  CHECK(contains(r.out, "\"skipped\": true"));
  CHECK(contains(r.err, "first: passed (1 steps)"));
  CHECK(contains(r.err, "second: skipped"));
}

TEST_CASE("walkthrough --role runs only that role") {
  TempDir dir;
  writeFixture(dir, false);
  const Run r = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--role", "second"});
  CHECK(r.code == 0);
  CHECK(contains(r.out, "\"role\": \"second\""));
  CHECK_FALSE(contains(r.out, "\"role\": \"first\""));

  const Run unknown = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--role", "third"});
  CHECK(unknown.code == 1);
  CHECK(contains(unknown.out, "\"skipped\": false"));
}

TEST_CASE("content can't reach the terminal raw through stderr") {
  TempDir dir;
  writeFixture(dir, true);
  // A role id carrying an escape sequence (clear screen) and a bidi override.
  const Run r = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--role",
                     "x\x1b[2J\xE2\x80\xAEy"});
  CHECK(r.code == 1);
  CHECK_FALSE(contains(r.err, "\x1b"));
  CHECK_FALSE(contains(r.err, "\xE2\x80\xAE"));
  CHECK(contains(r.err, "x\\x1b[2J\\u202ey: FAILED"));
  // stdout is JSON, escaped by the JSON writer.
  CHECK(contains(r.out, "x\\u001b[2J"));
}

TEST_CASE("the example walkthrough passes for both roles") {
  const Run r = run({"walkthrough", "--content", kExampleContent.string(), "--adventure", "example"});
  CHECK(r.code == 0);
  CHECK(contains(r.out, "\"ok\": true"));
  CHECK(contains(r.out, "\"role\": \"archivist\""));
  CHECK(contains(r.out, "\"role\": \"gardener\""));
  CHECK_FALSE(contains(r.out, "\"passed\": false"));
}

TEST_CASE("Escape on a scene opens the in-game menu") {
  // The wait finishes the typewriter reveal, so Escape isn't spent on it.
  const Run r = run({"play", "--content", kExampleContent.string(), "--adventure", "example", "--role", "archivist",
                     "--keys", "wait:60000 esc"});
  CHECK(r.code == 0);
  CHECK(contains(r.out, "\"screen\": \"menu\""));
  CHECK(contains(r.out, "\"sceneId\": \"reading_room\""));
}

TEST_CASE("Enter on the error screen tries again; with the files unchanged the error stays") {
  TempDir dir;
  dir.write("adv/adventure.toml", "format = 2\n");
  const Run r = run({"play", "--content", dir.path.string(), "--adventure", "adv", "--role", "first", "--keys",
                     "enter enter"});
  CHECK(r.code == 1);
  CHECK(contains(r.out, "\"stepsRun\": 2"));
  CHECK(contains(r.out, "\"screen\": \"error\""));
  CHECK(contains(r.out, "adv/adventure.toml, line 1: unsupported format 2"));
}

TEST_CASE("play --library chooses the adventure and the role with keys") {
  TempDir dir;
  writeFixture(dir, true);  // adv/: roles first and second
  dir.write("other/adventure.toml",
            "format = 1\nid = \"other\"\ntitle = \"Other\"\n"
            "[[roles]]\nid = \"solo\"\nname = \"Solo\"\ndescription = \"One.\"\nstart = \"a\"\nfile = \"solo.toml\"\n");
  const Run r = run({"play", "--library", "--content", dir.path.string(), "--keys", "type:12"});
  CHECK(r.code == 0);
  CHECK(contains(r.out, "\"library\": true"));
  CHECK_FALSE(contains(r.out, "\"adventure\": "));
  CHECK(contains(r.out, "\"adventureDir\": \"adv\""));
  CHECK(contains(r.out, "\"roleId\": \"second\""));
  CHECK(contains(r.out, "\"screen\": \"scene\""));

  const Run listed = run({"play", "--library", "--content", dir.path.string()});
  CHECK(listed.code == 0);
  CHECK(contains(listed.out, "\"screen\": \"library\""));
  CHECK(contains(listed.out, "\"adventureDir\": \"\""));

  for (const auto& args : std::vector<std::vector<std::string>>{
           {"play", "--library", "--content", dir.path.string(), "--adventure", "adv"},
           {"play", "--library", "--content", dir.path.string(), "--role", "first"},
           {"play", "--library=yes", "--content", dir.path.string()},
           {"walkthrough", "--library", "--content", dir.path.string(), "--adventure", "adv"}}) {
    const Run bad = run(args);
    CHECK(bad.code == 2);
    CHECK(contains(bad.err, "--library"));
  }
}

TEST_CASE("an error quoting hidden controls reaches stdout's JSON escaped, as it reaches stderr") {
  TempDir dir;
  dir.write("adv/adventure.toml",
            "format = 1\nid = \"adv\"\ntitle = \"Probe\"\n"
            "[[roles]]\nid = \"first\"\nname = \"First\"\ndescription = \"One.\"\nstart = \"a\"\nfile = \"first.toml\"\n");
  // A CSI and a right-to-left override in a value the loader quotes back.
  dir.write("adv/first.toml",
            "[scenes.a]\ntitle = \"A\"\ntext = \"Start.\"\n[[scenes.a.actions]]\nlabel = \"Try\"\n"
            "prompt = \"Say it.\"\nderived_from = [\"\\u009b2J\\u202epilot:buoy\"]\nanswers = [\"x\"]\n");
  const Run r = run({"play", "--content", dir.path.string(), "--adventure", "adv", "--role", "first"});
  CHECK(r.code == 1);
  CHECK(contains(r.out, "\"screen\": \"error\""));
  CHECK_FALSE(contains(r.out, "\xC2\x9B"));
  CHECK_FALSE(contains(r.out, "\xE2\x80\xAE"));
  CHECK(contains(r.out, "'\\u009b2J\\u202epilot:buoy'"));
  CHECK_FALSE(contains(r.err, "\xC2\x9B"));
  CHECK(contains(r.err, "\\u009b2J\\u202epilot:buoy"));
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

// ---- compiled role packages ---------------------------------------------------

TEST_CASE("compile stages adventure.toml and one package per role, the same bytes every time") {
  TempDir out;
  const Run r = run({"compile", "--content", kExampleContent.string(), "--adventure", "example", "--out",
                     (out.path / "a").string()});
  REQUIRE(r.code == 0);
  CHECK(contains(r.out, "\"command\": \"compile\""));
  CHECK(contains(r.out, "\"ok\": true"));
  CHECK(contains(r.out, "\"package\": \"archivist.tpk\""));
  CHECK(contains(r.out, "\"package\": \"gardener.tpk\""));
  CHECK(contains(r.out, "\"packageSha256\": \""));
  CHECK(contains(r.out, "\"packageLimitBytes\": 32768"));
  const fs::path staged = out.path / "a" / "example";
  CHECK(readAll(staged / "adventure.toml") == readAll(kExampleContent / "example" / "adventure.toml"));
  CHECK(fs::file_size(staged / "archivist.tpk") > 0);
  CHECK(fs::file_size(staged / "gardener.tpk") > 0);
  CHECK_FALSE(fs::exists(staged / "archivist.toml"));
  CHECK_FALSE(fs::exists(staged / "walkthrough.toml"));

  const Run again = run({"compile", "--content", kExampleContent.string(), "--adventure", "example", "--out",
                         (out.path / "b").string()});
  REQUIRE(again.code == 0);
  for (const char* f : {"adventure.toml", "archivist.tpk", "gardener.tpk"}) {
    CAPTURE(f);
    CHECK(readAll(out.path / "b" / "example" / f) == readAll(staged / f));
  }

  // Never over an existing folder.
  const Run over = run({"compile", "--content", kExampleContent.string(), "--adventure", "example", "--out",
                        (out.path / "a").string()});
  CHECK(over.code == 2);
  CHECK(over.out.empty());
  CHECK(contains(over.err, "exists"));

  // The staged folder plays with --compiled, and its packages compare
  // equal to the TOML's walkthroughs; without --compiled it has no role TOML.
  const Run play = run({"play", "--content", (out.path / "a").string(), "--adventure", "example", "--role",
                        "archivist", "--compiled", "--keys", "wait:60000 enter"});
  CHECK(play.code == 0);
  CHECK(contains(play.out, "\"screen\": \"actions\""));
  const Run toml = run({"play", "--content", (out.path / "a").string(), "--adventure", "example", "--role",
                        "archivist", "--keys", "wait:60000"});
  CHECK(toml.code == 1);
  CHECK(contains(toml.out, "archivist.toml: file not found"));
  const Run compare = run({"walkthrough", "--content", kExampleContent.string(), "--adventure", "example",
                           "--compiled", "--packages", (out.path / "a").string()});
  CHECK(compare.code == 0);
  CHECK(contains(compare.err, "archivist: the package plays the same"));
  CHECK(contains(compare.err, "gardener: the package plays the same"));
}

TEST_CASE("compile writes nothing when a role doesn't compile, and says which") {
  TempDir dir;
  writeFixture(dir, true);
  dir.write("adv/second.toml", "[scenes.a]\ntitle = \"A\"\n");  // no text
  TempDir out;
  const Run r = run({"compile", "--content", dir.path.string(), "--adventure", "adv", "--out", out.path.string()});
  CHECK(r.code == 1);
  CHECK(contains(r.out, "\"ok\": false"));
  CHECK(contains(r.err, "adv/second.toml"));
  CHECK_FALSE(fs::exists(out.path / "adv"));
}

TEST_CASE("compile removes the folder it made when a package can't be written") {
  // A 252-byte role file name is a file name on the host; its package's
  // 256 bytes are one byte past what the file system takes.
  TempDir dir;
  writeFixture(dir, true);
  const std::string longName(252, 'r');
  dir.write("adv/adventure.toml",
            "format = 1\nid = \"adv\"\ntitle = \"Fixture\"\n"
            "[[roles]]\nid = \"first\"\nname = \"First\"\ndescription = \"One.\"\nstart = \"a\"\nfile = \"first.toml\"\n"
            "[[roles]]\nid = \"second\"\nname = \"Second\"\ndescription = \"Two.\"\nstart = \"a\"\nfile = \"" +
                longName + "\"\n");
  dir.write("adv/" + longName, readAll(dir.path / "adv" / "second.toml"));
  TempDir out;
  const Run r = run({"compile", "--content", dir.path.string(), "--adventure", "adv", "--out", out.path.string()});
  CHECK(r.code == 5);  // kExitIo
  CHECK(contains(r.err, longName + ".tpk; nothing was staged"));
  CHECK_FALSE(fs::exists(out.path / "adv"));
  CHECK(fs::exists(out.path));  // the --out folder itself stays
}

TEST_CASE("walkthrough --compiled compares each role's package with its TOML") {
  TempDir dir;
  writeFixture(dir, true);
  const Run r = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--compiled"});
  CHECK(r.code == 0);
  CHECK(contains(r.out, "\"compiled\": true"));
  CHECK(contains(r.out, "\"savesCompared\": 1"));
  CHECK(contains(r.err, "first: the package plays the same (1 saves, 1 resumes compared)"));

  // A staged package from other content fails the comparison.
  TempDir other;
  writeFixture(other, true);
  other.write("adv/first.toml",
              "[scenes.a]\ntitle = \"A\"\ntext = \"Elsewhere.\"\n"
              "[[scenes.a.actions]]\nlabel = \"Go on\"\ngoto = \"b\"\n"
              "[scenes.b]\ntitle = \"B\"\ntext = \"The end.\"\nending = true\n");
  TempDir out;
  REQUIRE(run({"compile", "--content", other.path.string(), "--adventure", "adv", "--out", out.path.string()}).code ==
          0);
  const Run differs = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--compiled",
                           "--packages", out.path.string()});
  CHECK(differs.code == 1);
  CHECK(contains(differs.err, "first: the staged first.tpk isn't what the TOML compiles to now: compile again"));
  CHECK(contains(differs.out, "\"staged\": \"differs\""));
  CHECK(contains(differs.err, "first: the package FAILED the comparison"));
  CHECK(contains(differs.out, "the screen text differs"));
}

TEST_CASE("walkthrough --packages fails a staged folder the TOML no longer compiles to, even if it plays") {
  // An edit that the walkthrough doesn't reach: the old package plays the
  // walkthrough just as well, but it isn't the content any more.
  TempDir dir;
  writeFixture(dir, true);
  TempDir out;
  REQUIRE(run({"compile", "--content", dir.path.string(), "--adventure", "adv", "--out", out.path.string()}).code ==
          0);
  const Run same = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--compiled",
                        "--packages", out.path.string()});
  CHECK(same.code == 0);
  CHECK(contains(same.out, "\"staged\": \"same\""));
  CHECK(contains(same.out, "\"stagedAdventureToml\": \"same\""));

  dir.write("adv/first.toml", readAll(dir.path / "adv" / "first.toml") + "[scenes.c]\ntitle = \"C\"\ntext = \"Unseen.\"\n");
  const Run stale = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--compiled",
                         "--packages", out.path.string()});
  CHECK(stale.code == 1);
  CHECK(contains(stale.err, "first: the staged first.tpk isn't what the TOML compiles to now: compile again"));
  CHECK(contains(stale.err, "first: the package plays the same"));
  CHECK(contains(stale.out, "\"ok\": false"));

  // A staged adventure.toml from other content.
  writeFixture(dir, true);
  const fs::path manifest = out.path / "adv" / "adventure.toml";
  { std::ofstream(manifest, std::ios::binary | std::ios::app) << "# edited\n"; }
  const Run toml = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--compiled",
                        "--packages", out.path.string()});
  CHECK(toml.code == 1);
  CHECK(contains(toml.err, "the staged adventure.toml isn't the content's: compile again"));
  CHECK(contains(toml.out, "\"stagedAdventureToml\": \"differs\""));
}

TEST_CASE("walkthrough --compiled plays a role over the TOML path's limits against the rules") {
  TempDir dir;
  writeFixture(dir, true);
  // A comment past the TOML path's 24 KB: within the compiler's limits.
  dir.write("adv/first.toml", readAll(dir.path / "adv" / "first.toml") + "# " + std::string(24576, 'c') + "\n");
  const Run toml = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv"});
  CHECK(toml.code == 1);
  CHECK(contains(toml.err, "first: FAILED"));
  const Run r = run({"walkthrough", "--content", dir.path.string(), "--adventure", "adv", "--compiled"});
  CHECK(r.code == 0);
  CHECK(contains(r.err, "first: passed (1 steps)"));
  CHECK(contains(r.err, "first: over the TOML path's limits; the package plays as the rules do (1 resumes checked"));
  CHECK(contains(r.out, "\"packageOnly\": true"));
}

TEST_CASE("play --compiled names the compiler's problem when a role doesn't compile") {
  TempDir dir;
  writeFixture(dir, true);
  dir.write("adv/first.toml", "[scenes.a]\ntitle = \"A\"\n");
  const Run r = run({"play", "--content", dir.path.string(), "--adventure", "adv", "--role", "first", "--compiled"});
  CHECK(r.code == 1);
  CHECK(contains(r.out, "\"compileError\": \"adv/first.toml"));
  CHECK(contains(r.err, "the compiler: adv/first.toml"));
}

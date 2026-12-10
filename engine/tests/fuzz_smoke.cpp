// A seeded fuzz smoke test: mutates the reference adventure's files and
// loads and plays them, which must never crash, abort or trip a sanitizer.
// CTest runs a few thousand iterations with a fixed seed; run it by hand with
// more for a deeper search:
//
//   tandem_engine_fuzz <iterations> <seed>
//
// Deterministic for a given seed, so a crash is reproducible.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "support.hpp"
#include "tandem/framebuffer.hpp"
#include "tandem/game.hpp"
#include "tandem/walkthrough.hpp"

namespace {

class Rng {
 public:
  explicit Rng(std::uint64_t seed) : state_(seed == 0 ? 0x9E3779B97F4A7C15ull : seed) {}
  std::uint64_t next() {  // xorshift64*
    state_ ^= state_ >> 12;
    state_ ^= state_ << 25;
    state_ ^= state_ >> 27;
    return state_ * 0x2545F4914F6CDD1Dull;
  }
  std::size_t below(std::size_t n) { return n == 0 ? 0 : static_cast<std::size_t>(next() % n); }

 private:
  std::uint64_t state_;
};

// Bytes that matter to TOML and to the engine's rules.
const char kInteresting[] = "[]{}=.,\"'\n#\\ :!_-0123456789aeTfx\t\r";

std::string mutate(std::string s, Rng& rng) {
  const std::size_t edits = 1 + rng.below(8);
  for (std::size_t e = 0; e < edits; ++e) {
    const std::size_t at = rng.below(s.size() + 1);
    switch (rng.below(7)) {
      case 0:  // flip a bit
        if (!s.empty()) {
          s[at % s.size()] = static_cast<char>(s[at % s.size()] ^ (1 << rng.below(8)));
        }
        break;
      case 1:  // insert an interesting byte
        s.insert(at, 1, kInteresting[rng.below(sizeof kInteresting - 1)]);
        break;
      case 2:  // insert any byte
        s.insert(at, 1, static_cast<char>(rng.below(256)));
        break;
      case 3:  // delete a range
        s.erase(at, rng.below(32));
        break;
      case 4: {  // duplicate a range
        const std::string piece = s.substr(at, rng.below(64));
        s.insert(rng.below(s.size() + 1), piece);
        break;
      }
      case 5:  // truncate
        s.resize(at);
        break;
      default: {  // repeat a byte many times (deep nesting, long keys)
        const char c = kInteresting[rng.below(8)];
        s.insert(at, rng.below(400), c);
        break;
      }
    }
  }
  return s;
}

}  // namespace

int main(int argc, char** argv) {
  const long iterations = argc > 1 ? std::strtol(argv[1], nullptr, 10) : 3000;
  const std::uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 20261210;
  const tandem::test::MemoryStorage example = tandem::test::exampleContent();
  const std::vector<std::string> files = {"example/adventure.toml", "example/archivist.toml",
                                          "example/gardener.toml", "example/walkthrough.toml"};
  for (const std::string& f : files) {
    if (example.files.at(f).empty()) {
      std::fprintf(stderr, "fuzz: %s is empty or missing\n", f.c_str());
      return 2;
    }
  }
  Rng rng(seed);
  tandem::Framebuffer frame;
  long errors = 0;
  for (long i = 0; i < iterations; ++i) {
    tandem::test::MemoryStorage content = example;
    const std::string& target = files[rng.below(files.size())];
    content.files[target] = mutate(content.files[target], rng);

    tandem::test::MemoryStorage saves;
    tandem::Game game(content, saves, tandem::Game::Options{"example", rng.below(2) == 0 ? "archivist" : ""});
    for (int k = 0; k < 12; ++k) {
      const char keys[] = "1i.;\n\x1b 4";
      const char c = keys[rng.below(sizeof keys - 1)];
      if (c == '\n') {
        game.handleKey(tandem::namedKey(tandem::Key::Enter));
      } else if (c == '\x1b') {
        game.handleKey(tandem::namedKey(tandem::Key::Escape));
      } else {
        game.handleKey(tandem::characterKey(c));
      }
      game.tick(50);
    }
    game.render(frame);
    errors += game.snapshot().screen == "error" ? 1 : 0;
    game.reloadContent();
    (void)tandem::runWalkthrough(content, "example", "archivist");
    (void)tandem::runWalkthrough(content, "example", "gardener");
  }
  std::printf("fuzz: %ld iterations, seed %llu, %ld ended on the error screen, no crash\n", iterations,
              static_cast<unsigned long long>(seed), errors);
  return 0;
}

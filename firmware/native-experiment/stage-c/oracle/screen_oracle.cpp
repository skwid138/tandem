// tandem-stagec-oracle: the host reference for the native stage C suite.
//
// It plays the engine as tandem-headless's `play --library --saves` does
// (platform/headless/headless_cli.cpp: HostStorage for the content and the
// saves, key scripts from platform/host/key_script.hpp, Game::tick for a
// wait and Game::handleKey for a key), but in segments: after each
// --segment it records what the suite compares with the native device at
// the same point:
//   - the frame's FNV-1a 64 hash, over every pixel's two bytes, low byte
//     first, row-major (the test protocol's frame hash);
//   - Game::screenText(), the text the test protocol's `screen` reports
//     while a game is playing, which tandem-headless doesn't print;
//   - Game::snapshot(), as tandem-headless's report gives it.
// A run is one power-on: a second run over the same --saves is a power
// cycle. The suite checks that the oracle's frames equal tandem-headless's
// for the same keys, so the two references can't drift apart unnoticed.
// --compiled reads every role from its compiled package, as the
// compiled-content firmware does (Game::Options::compiledRoles), straight
// from <root> (a folder staged by `tandem-headless compile`, with no role
// TOML); the output says which reader played ("compiledRoles").
//
// Output: one JSON object ("version": 1) on stdout. Exit: 0 played, 2 usage
// or a malformed key script, 5 an unreadable key file, content root or PNG.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "host_storage.hpp"
#include "key_script.hpp"
#include "png_writer.hpp"
#include "tandem/framebuffer.hpp"
#include "tandem/game.hpp"

namespace {

std::string jsonString(const std::string& s) {
  std::string out = "\"";
  for (const unsigned char c : s) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c < 0x20 || c >= 0x7F) {
      char buf[8];
      std::snprintf(buf, sizeof buf, "\\u%04x", c);
      out += buf;
    } else {
      out += static_cast<char>(c);
    }
  }
  return out + "\"";
}

std::string jsonArray(const std::vector<std::string>& items) {
  std::string out = "[";
  for (std::size_t i = 0; i < items.size(); ++i) out += (i ? ", " : "") + jsonString(items[i]);
  return out + "]";
}

std::string frameHash(const tandem::Framebuffer& frame) {
  std::uint64_t h = 0xcbf29ce484222325ull;
  const std::size_t n = static_cast<std::size_t>(frame.width()) * static_cast<std::size_t>(frame.height());
  for (std::size_t i = 0; i < n; ++i) {
    const std::uint16_t p = frame.data()[i];
    h = (h ^ (p & 0xFFu)) * 0x100000001b3ull;
    h = (h ^ (p >> 8)) * 0x100000001b3ull;
  }
  char buf[17];
  std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
  return buf;
}

void usage(std::FILE* out) {
  std::fprintf(out,
               "usage: tandem-stagec-oracle --content <root> --saves <dir> (--segment <keys> | --segment-file <path>)...\n"
               "                            [--png-dir <dir>] [--compiled]\n"
               "  Plays the library of <root> with saves in <dir>; after each segment (tandem-headless key-script\n"
               "  syntax) prints the frame hash, the screen text and the snapshot as JSON on stdout.\n");
}

}  // namespace

int main(int argc, char** argv) {
  std::string content, saves, pngDir;
  std::vector<std::string> segments;
  bool compiled = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const bool hasValue = i + 1 < argc;
    if (a == "-h" || a == "--help") {
      usage(stdout);
      return 0;
    } else if (a == "--content" && hasValue) {
      content = argv[++i];
    } else if (a == "--saves" && hasValue) {
      saves = argv[++i];
    } else if (a == "--compiled") {
      compiled = true;
    } else if (a == "--png-dir" && hasValue) {
      pngDir = argv[++i];
    } else if (a == "--segment" && hasValue) {
      segments.emplace_back(argv[++i]);
    } else if (a == "--segment-file" && hasValue) {
      std::ifstream in(argv[++i], std::ios::binary);
      if (!in) {
        std::fprintf(stderr, "oracle: cannot read %s\n", argv[i]);
        return 5;
      }
      segments.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    } else {
      usage(stderr);
      return 2;
    }
  }
  if (content.empty() || saves.empty() || segments.empty()) {
    usage(stderr);
    return 2;
  }
  std::vector<std::vector<tandem::host::ScriptStep>> scripts;
  for (std::size_t i = 0; i < segments.size(); ++i) {
    const auto parsed = tandem::host::parseKeyScript(segments[i]);
    if (!parsed.ok) {
      std::fprintf(stderr, "oracle: segment %zu: %s\n", i, parsed.error.c_str());
      return 2;
    }
    scripts.push_back(parsed.steps);
  }
  if (!std::filesystem::is_directory(content)) {
    std::fprintf(stderr, "oracle: content root is not a directory: %s\n", content.c_str());
    return 5;
  }

  tandem::host::HostStorage contentStorage(content);
  tandem::host::HostStorage saveStorage(saves);
  auto frame = std::make_unique<tandem::Framebuffer>();
  tandem::Game::Options options{"", "", true};
  options.compiledRoles = compiled;
  tandem::Game game(contentStorage, saveStorage, options);

  std::ostringstream out;
  out << "{\"version\": 1, \"tool\": \"tandem-stagec-oracle\", \"compiledRoles\": " << (compiled ? "true" : "false")
      << ", \"segments\": [";
  for (std::size_t i = 0; i < scripts.size(); ++i) {
    for (const auto& step : scripts[i]) {
      if (step.kind == tandem::host::ScriptStep::Kind::Wait) {
        game.tick(step.waitMs);
      } else {
        game.handleKey(step.key);
      }
      // Drained after every step, as tandem-headless's report does.
      tandem::Cue cues[16];
      while (game.takeCues(cues, 16) == 16) {
      }
    }
    game.render(*frame);
    std::string png;
    if (!pngDir.empty()) {
      png = (std::filesystem::path(pngDir) / ("segment-" + std::to_string(i) + ".png")).string();
      if (!tandem::host::writePng(*frame, png)) {
        std::fprintf(stderr, "oracle: cannot write %s\n", png.c_str());
        return 5;
      }
    }
    const tandem::GameSnapshot s = game.snapshot();
    out << (i ? ", " : "") << "{\"index\": " << i << ", \"frameHash\": " << jsonString(frameHash(*frame))
        << ", \"screenText\": " << jsonString(game.screenText()) << ", \"snapshot\": {\"screen\": "
        << jsonString(s.screen) << ", \"adventureDir\": " << jsonString(s.adventureDir)
        << ", \"roleId\": " << jsonString(s.roleId) << ", \"sceneId\": " << jsonString(s.sceneId)
        << ", \"flags\": " << jsonArray(s.flags) << ", \"items\": " << jsonArray(s.items)
        << ", \"error\": " << jsonString(s.error) << "}, \"png\": " << (png.empty() ? "null" : jsonString(png))
        << "}";
  }
  out << "]}\n";
  std::fputs(out.str().c_str(), stdout);
  return 0;
}

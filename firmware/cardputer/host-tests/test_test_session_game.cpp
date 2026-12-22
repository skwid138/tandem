// The test protocol driven through the real engine: a Session over a host
// "device" built from the firmware's own pure parts (SdStorage on the
// repository's content/, the keyboard path decodeKeyEvent -> M5Cardputer's
// table -> KeyTranslator) and a real tandem::Game, stepped like main.cpp's
// loop. Evidence about the protocol and the engine on the host (HOST), not
// about the device: main.cpp, the serial port, the panel and the SD card
// are not here.

#include <doctest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include <unistd.h>
#include <cstring>

#include "dump_codec.hpp"
#include "loop_timing.hpp"
#include "m5_keymap.hpp"
#include "sd_storage.hpp"
#include "tca8418.hpp"
#include "test_hooks/test_protocol.hpp"

using namespace tandem::cardputer::testhooks;
using tandem::cardputer::decodeKeyEvent;
using tandem::cardputer::KeyTranslator;
using tandem::cardputer::LineSink;
using tandem::cardputer::SdCard;
using tandem::cardputer::SdStorage;

namespace {

struct MountedCard final : SdCard {
  bool mounted() const override { return true; }
  bool remount() override { return true; }
};

struct TempDir {
  std::string path;
  TempDir() {
    std::string tmpl = (std::filesystem::temp_directory_path() / "tandem-testhooks-XXXXXX").string();
    const char* dir = ::mkdtemp(tmpl.data());
    REQUIRE(dir != nullptr);
    path = dir;
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

struct CaptureSink final : LineSink {
  std::string written;
  std::size_t room() override { return 2048; }
  void write(const char* data, std::size_t size) override { written.append(data, size); }
};

// One device: a game over the library of content/, saves in `savesRoot`.
class HostDevice final : public Target {
 public:
  explicit HostDevice(const std::string& savesMount)
      : content_(card_, TANDEM_REPO_ROOT, "content"), saves_(card_, savesMount, "saves") {
    tandem::Game::Options options;
    options.library = true;
    game_ = std::make_unique<tandem::Game>(content_, saves_, options);
  }

  // One pass of main.cpp's loop, with the test glue around it: an engine
  // event first, then the keyboard poll (one injected raw event), then
  // tick, render and the session's turn.
  void pass(Session& session) {
    tandem::KeyEvent e;
    if (session.nextEvent(e)) game_->handleKey(e);
    std::uint8_t raw = 0;
    if (session.nextRaw(raw)) {
      if (const auto t = decodeKeyEvent(raw)) {
        const auto id = static_cast<std::uint8_t>(t->y * 14 + t->x);
        const auto codes = m5keymap::codesAt(t->x, t->y);
        if (t->pressed) {
          if (const auto ev = keys_.press(id, codes, now_)) game_->handleKey(*ev);
        } else {
          keys_.release(id, codes);
        }
      }
    }
    if (const auto ev = keys_.repeat(now_)) game_->handleKey(*ev);
    game_->tick(tandem::cardputer::tickDelta(now_, lastTick_));
    lastTick_ = now_;
    if (game_->needsRender()) {
      game_->render(frame_);
      ++presents_;
    }
    session.afterPass(now_);
    now_ += 20;  // simulated: the device's passes take 5 to 40 ms
  }

  const char* firmware() override { return "0.0.0-test+ghost"; }
  std::uint32_t bootId() override { return 1; }
  const char* resetReason() override { return "poweron"; }
  const char* mode() override { return "playing"; }
  CodesAt keyMap() override { return m5keymap::codesAt; }
  ScreenSource screen(char* out, std::size_t cap, std::size_t& len) override {
    const std::string text = game_->screenText();
    len = text.size() < cap ? text.size() : cap;
    std::memcpy(out, text.data(), len);
    return ScreenSource::Game;
  }
  bool snapshot(tandem::GameSnapshot& out) override {
    out = game_->snapshot();
    return true;
  }
  FrameInfo frame() override {
    FrameInfo f;
    f.pixels = frame_.data();
    f.width = frame_.width();
    f.height = frame_.height();
    f.count = static_cast<std::size_t>(f.width * f.height);
    f.displayWidth = 240;
    f.displayHeight = 135;
    f.pending = game_->needsRender();
    f.presents = presents_;
    return f;
  }
  Memory memory() override { return {}; }
  std::size_t takeCues(tandem::Cue* out, std::size_t capacity) override { return game_->takeCues(out, capacity); }

  tandem::Game& game() { return *game_; }
  const tandem::Framebuffer& framebuffer() const { return frame_; }
  std::uint32_t now() const { return now_; }

 private:
  MountedCard card_;
  SdStorage content_;
  SdStorage saves_;
  std::unique_ptr<tandem::Game> game_;
  tandem::Framebuffer frame_;
  KeyTranslator keys_;
  std::uint32_t now_ = 1000;
  std::uint32_t lastTick_ = 1000;
  std::uint32_t presents_ = 0;
};

// Sends one command and runs passes until its terminal line; returns every
// line it wrote.
std::vector<std::string> command(HostDevice& device, Session& session, CaptureSink& sink, const std::string& line,
                                 int maxPasses = 2000) {
  const std::size_t from = sink.written.size();
  for (char c : line + "\n") session.feed(static_cast<std::uint8_t>(c), device.now());
  for (int i = 0; i < maxPasses; ++i) {
    device.pass(session);
    if (session.idle()) break;
  }
  std::vector<std::string> lines;
  std::size_t at = from;
  while (at < sink.written.size()) {
    const std::size_t end = sink.written.find('\n', at);
    REQUIRE(end != std::string::npos);
    lines.push_back(sink.written.substr(at, end - at));
    at = end + 1;
  }
  REQUIRE_FALSE(lines.empty());
  return lines;
}

std::string screenOf(const std::vector<std::string>& lines) {
  std::string text;
  for (const auto& l : lines) {
    const auto at = l.find(" line ");
    if (at == std::string::npos) continue;
    const auto sp = l.find(' ', at + 6);
    text += l.substr(sp + 1) + "\n";
  }
  return text;
}

std::string field(const std::string& line, const std::string& key) {
  const auto at = line.find(" " + key + "=");
  if (at == std::string::npos) return {};
  const auto from = at + key.size() + 2;
  return line.substr(from, line.find(' ', from) - from);
}

// Plays the gardener's first steps through the protocol: choose the
// adventure and role on the library screen, take the watering can, try a
// wrong word and the right one at the letter wheels.
void playGardenerOpening(HostDevice& device, Session& session, CaptureSink& sink, bool engineLevel) {
  const std::string key = engineLevel ? "ekey" : "key";
  const std::string text = engineLevel ? "etext" : "text";
  auto ok = [&](const std::string& line) {
    const auto lines = command(device, session, sink, line);
    CAPTURE(line);
    REQUIRE(lines.back().find(" ok ") != std::string::npos);
    return lines;
  };
  ok("@tandem 10 " + text + " 12");  // the first adventure, its second role
  ok("@tandem 11 sync 20000");
  ok("@tandem 12 " + key + " enter");  // the actions
  ok("@tandem 13 " + text + " 1");     // Take the watering can
  ok("@tandem 14 sync 20000");
  ok("@tandem 15 " + key + " enter enter");  // past the message, then the actions
  ok("@tandem 16 " + text + " 1");  // Turn the letter wheels, now the only action
  ok("@tandem 17 sync 20000");
  ok("@tandem 18 cues");  // drained, so the next cues are the answer's
  ok("@tandem 19 " + text + " rose");
  ok("@tandem 20 " + key + " enter");
  ok("@tandem 21 sync 20000");
  CHECK(ok("@tandem 22 cues").back().find("rejected") != std::string::npos);
  ok("@tandem 23 " + key + " bksp bksp bksp bksp");
  ok("@tandem 24 " + text + " fern");
  ok("@tandem 25 " + key + " enter");
  ok("@tandem 26 sync 20000");
  CHECK(ok("@tandem 27 cues").back().find("accepted") != std::string::npos);
  ok("@tandem 28 " + key + " enter");  // past the message, back to the scene
  ok("@tandem 29 sync 20000");
}

}  // namespace

TEST_CASE("the protocol plays the real engine through the keyboard path, and a resume after a restart matches") {
  TempDir saves;
  std::vector<std::string> stateBefore;
  std::string screenBefore;
  {
    HostDevice device(saves.path);
    CaptureSink sink;
    Session session(device, sink);
    const auto hello = command(device, session, sink, "@tandem 1 hello");
    CHECK(hello.back().rfind("[tandem] test 1 ok hello proto=2 ", 0) == 0);
    const std::string library = screenOf(command(device, session, sink, "@tandem 2 screen"));
    CHECK(library.find("Choose an adventure:") != std::string::npos);
    CHECK(library.find("1. The Two Keys") != std::string::npos);

    playGardenerOpening(device, session, sink, false);
    stateBefore = command(device, session, sink, "@tandem 30 state");
    CHECK(stateBefore.back() == "[tandem] test 30 ok state screen=scene role=gardener scene=potting_shed flags=1 items=1");
    CHECK(std::find(stateBefore.begin(), stateBefore.end(), "[tandem] test 30 flag greenhouse_open") != stateBefore.end());
    CHECK(std::find(stateBefore.begin(), stateBefore.end(), "[tandem] test 30 item watering_can") != stateBefore.end());
    screenBefore = screenOf(command(device, session, sink, "@tandem 31 screen"));

    // The game saved through the firmware's SdStorage, in one of its slots.
    const bool saved = std::filesystem::exists(saves.path + "/saves/example/slot0/gardener.sav") ||
                       std::filesystem::exists(saves.path + "/saves/example/slot1/gardener.sav");
    CHECK(saved);

    // The frame dump decodes to the device's frame buffer, byte for byte,
    // and to the hash that `frame` reports: what a host should check.
    const auto frame = command(device, session, sink, "@tandem 32 frame");
    const auto dump = command(device, session, sink, "@tandem 33 dump");
    REQUIRE(dump.back().rfind("[tandem] test 33 ok dump ", 0) == 0);
    CHECK(dump.size() == std::stoul(field(dump.back(), "chunks")) + 1);
    std::string b64;
    for (std::size_t i = 0; i + 1 < dump.size(); ++i) {
      const std::string prefix = "[tandem] test 33 dump " + std::to_string(i) + " ";
      REQUIRE(dump[i].rfind(prefix, 0) == 0);
      b64 += dump[i].substr(prefix.size());
    }
    const auto encoded = dumpcodec::fromBase64(b64);
    CHECK(encoded.size() == std::stoul(field(dump.back(), "bytes")));
    const auto decoded = dumpcodec::decodeRle16(encoded);
    const tandem::Framebuffer& fb = device.framebuffer();
    const std::vector<std::uint16_t> pixels(fb.data(), fb.data() + fb.width() * fb.height());
    CHECK(decoded == dumpcodec::pixelBytes(pixels));
    char hash[17];
    // The spec's hash: FNV-1a 64 over the pixels' bytes, low byte first,
    // which is the decoded byte stream as it stands.
    std::snprintf(hash, sizeof hash, "%016llx",
                  static_cast<unsigned long long>(
                      fnv1a64(reinterpret_cast<const char*>(decoded.data()), decoded.size())));
    CHECK(field(dump.back(), "hash") == hash);
    CHECK(field(frame.back(), "hash") == hash);
  }
  // A restart: a new game over the same card, as after a reset.
  {
    HostDevice device(saves.path);
    CaptureSink sink;
    Session session(device, sink);
    command(device, session, sink, "@tandem 40 text 12");
    command(device, session, sink, "@tandem 41 sync 20000");
    auto stateAfter = command(device, session, sink, "@tandem 30 state");
    CHECK(stateAfter == stateBefore);
    CHECK(screenOf(command(device, session, sink, "@tandem 31 screen")) == screenBefore);
  }
}

TEST_CASE("both input boundaries reach the same state: keyboard-controller events and engine events") {
  TempDir savesRaw;
  TempDir savesEngine;
  HostDevice raw(savesRaw.path);
  HostDevice engine(savesEngine.path);
  CaptureSink sinkRaw;
  CaptureSink sinkEngine;
  Session sessionRaw(raw, sinkRaw);
  Session sessionEngine(engine, sinkEngine);
  playGardenerOpening(raw, sessionRaw, sinkRaw, false);
  playGardenerOpening(engine, sessionEngine, sinkEngine, true);
  CHECK(command(raw, sessionRaw, sinkRaw, "@tandem 50 state") ==
        command(engine, sessionEngine, sinkEngine, "@tandem 50 state"));
  CHECK(command(raw, sessionRaw, sinkRaw, "@tandem 51 screen") ==
        command(engine, sessionEngine, sinkEngine, "@tandem 51 screen"));
  CHECK(field(command(raw, sessionRaw, sinkRaw, "@tandem 52 frame").back(), "hash") ==
        field(command(engine, sessionEngine, sinkEngine, "@tandem 52 frame").back(), "hash"));
}

// The test build's protocol (src/test_hooks/test_protocol.*): framing,
// parsing, escaping, key planning, the frame encoder and the session's
// dispatch against a fake device. docs/research/test-build.md is the
// specification these tests hold the code to.

#include <doctest.h>

#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "dump_codec.hpp"
#include "m5_keymap.hpp"
#include "tca8418.hpp"
#include "test_hooks/test_protocol.hpp"

using namespace tandem::cardputer::testhooks;
using namespace dumpcodec;
using tandem::characterKey;
using tandem::Cue;
using tandem::Key;
using tandem::KeyEvent;
using tandem::namedKey;
using tandem::cardputer::decodeKeyEvent;
using tandem::cardputer::DeviceReadings;
using tandem::cardputer::KeyTranslator;
using tandem::cardputer::LineSink;

namespace {

// keyboard.cpp's path from a KEY_EVENT byte to KeyEvents: decode, look the
// key up in the table, translate. Repeats aren't simulated (no time passes).
struct Pipeline {
  KeyTranslator keys;
  std::vector<KeyEvent> events;
  void raw(std::uint8_t byte) {
    const auto t = decodeKeyEvent(byte);
    if (!t) return;
    const auto id = static_cast<std::uint8_t>(t->y * 14 + t->x);
    const auto codes = m5keymap::codesAt(t->x, t->y);
    if (t->pressed) {
      if (const auto e = keys.press(id, codes, 0)) events.push_back(*e);
    } else {
      keys.release(id, codes);
    }
  }
};

bool same(const KeyEvent& a, const KeyEvent& b) { return a.key == b.key && a.ch == b.ch; }

// Encodes the whole frame, returning the chunks.
std::vector<std::string> encodeAll(const std::vector<std::uint16_t>& px, std::size_t* encoded = nullptr) {
  FrameEncoder enc;
  enc.start(px.data(), px.size());
  std::vector<std::string> chunks;
  char buf[192 + 1];  // the spec's chunk: 144 encoded bytes, 192 base64 characters
  while (const std::size_t n = enc.nextChunk(buf, sizeof buf)) {
    REQUIRE(std::strlen(buf) == n);
    chunks.emplace_back(buf, n);
  }
  CHECK(enc.done());
  if (encoded) *encoded = enc.encodedBytes();
  return chunks;
}

}  // namespace

TEST_CASE("FNV-1a 64 matches its published check values, and the frame hash is over low-byte-first pixels") {
  CHECK(fnv1a64("", 0) == 0xcbf29ce484222325ull);
  CHECK(fnv1a64("a", 1) == 0xaf63dc4c8601ec8cull);
  CHECK(fnv1a64("foobar", 6) == 0x85944171f73967e8ull);
  const std::uint16_t px[2] = {0x1234, 0xABCD};
  const std::uint8_t bytes[4] = {0x34, 0x12, 0xCD, 0xAB};
  CHECK(frameHash(px, 2) == fnv1a64(bytes, 4));
}

TEST_CASE("escaping keeps printable text and makes '[', backslashes and control bytes visible") {
  char out[64];
  auto esc = [&](std::string_view s, bool spaces = false, std::size_t cap = sizeof out) {
    return std::string(out, escapeInto(s, spaces, out, cap));
  };
  CHECK(esc("Walk to the stacks") == "Walk to the stacks");
  CHECK(esc("a\\b") == "a\\\\b");
  CHECK(esc("[tandem] status v=1") == "\\x5btandem] status v=1");
  CHECK(esc(std::string_view("\x01\x7f\xe9", 3)) == "\\x01\\x7f\\xe9");
  CHECK(esc(std::string_view("\x1f\x20\x7e", 3)) == "\\x1f ~");  // the printable range's edges
  CHECK(esc("two words=x", true) == "two\\x20words\\x3dx");
  CHECK(esc("two words=x", false) == "two words=x");
}

TEST_CASE("escaping cuts at an escape boundary, marks the cut and never passes its capacity") {
  char out[16];
  for (std::size_t cap = 2; cap <= sizeof out; ++cap) {
    const std::size_t n = escapeInto("abc[def\\ghi\x01jkl", false, out, cap);
    CHECK(n <= cap);
    const std::string s(out, n);
    if (s.size() >= 2 && s.substr(s.size() - 2) == "\\~") {
      // The kept part never ends inside an escape.
      const std::string kept = s.substr(0, s.size() - 2);
      const bool wholeEscapes = kept.find("\\x") == std::string::npos || kept.rfind("\\x") + 4 <= kept.size();
      CHECK(wholeEscapes);
    }
  }
  CHECK(escapeInto("abc", false, out, 1) == 0);
  CHECK(std::string(out, escapeInto("abcdefgh", false, out, 5)) == "abc\\~");
  CHECK(std::string(out, escapeInto("ab[", false, out, 5)) == "ab\\~");
  CHECK(std::string(out, escapeInto("abc", false, out, 3)) == "abc");
}

TEST_CASE("framing: command lines are kept, every other byte asks") {
  LineFramer f;
  std::uint32_t now = 1000;
  auto feed = [&f, &now](std::string_view s) {
    for (char c : s) f.feed(static_cast<std::uint8_t>(c), now);
  };
  char line[kMaxLine];
  std::size_t len = 0;

  SUBCASE("a bare newline asks, as a serial capture tool sends it") {
    feed("\n");
    CHECK(f.asks() == 1);
    CHECK_FALSE(f.popLine(line, len));
  }
  SUBCASE("ordinary text asks once per byte, line end included") {
    feed("hi\r\n");
    CHECK(f.asks() == 4);
  }
  SUBCASE("a command line asks nothing, with LF, CR or CR LF") {
    feed("@tandem hello\n@tandem 2 screen\r\n@tandem 3 frame\r");
    CHECK(f.asks() == 0);
    REQUIRE(f.popLine(line, len));
    CHECK(std::string(line, len) == "@tandem hello");
    REQUIRE(f.popLine(line, len));
    CHECK(std::string(line, len) == "@tandem 2 screen");
    CHECK_FALSE(f.popLine(line, len));  // the third waits: the queue holds two
    CHECK(f.takeBusy() == 1);
  }
  SUBCASE("'@' counts only at the start of a line") {
    feed("x@tandem hello\n");
    CHECK(f.asks() == 15);
    CHECK_FALSE(f.popLine(line, len));
    feed("@tandem hello\n");
    CHECK(f.popLine(line, len));
  }
  SUBCASE("a line too long is dropped whole and reported once") {
    feed("@");
    feed(std::string(160 + 10, 'a'));
    feed("\n");
    CHECK_FALSE(f.popLine(line, len));
    CHECK(f.takeOverlong() == 1);
    CHECK(f.takeOverlong() == 0);
    feed("@tandem hello\n");
    CHECK(f.popLine(line, len));
  }
  SUBCASE("a line of exactly the limit is kept") {
    const std::string full = "@tandem text " + std::string(160 - 13, 'z');
    REQUIRE(full.size() == 160);  // the spec's limit, not the header's
    feed(full);
    feed("\n");
    REQUIRE(f.popLine(line, len));
    CHECK(std::string(line, len) == full);
  }
  SUBCASE("one byte over the limit is too long") {
    feed("@tandem text " + std::string(160 - 12, 'z'));
    feed("\n");
    CHECK_FALSE(f.popLine(line, len));
    CHECK(f.takeOverlong() == 1);
  }
  SUBCASE("a CR-ended command swallows only an LF after it") {
    feed("@tandem hello\rx");
    CHECK(f.asks() == 1);  // the x
    REQUIRE(f.popLine(line, len));
    CHECK(std::string(line, len) == "@tandem hello");
  }
  SUBCASE("an unfinished line is dropped when an '@' follows a pause") {
    feed("@tandem 1 hel");
    now += 500;
    feed("@tandem 2 hello\n");
    CHECK(f.takeStale() == 1);
    REQUIRE(f.popLine(line, len));
    CHECK(std::string(line, len) == "@tandem 2 hello");
    CHECK_FALSE(f.popLine(line, len));
  }
  SUBCASE("an '@' within the pause belongs to the line") {
    feed("@tandem 1 text a");
    now += 499;
    feed("@b\n");
    CHECK(f.takeStale() == 0);
    REQUIRE(f.popLine(line, len));
    CHECK(std::string(line, len) == "@tandem 1 text a@b");
  }
  SUBCASE("someone typing slowly keeps the line") {
    for (char c : std::string("@tandem 1 hello")) {
      feed(std::string(1, c));
      now += 2000;
    }
    feed("\n");
    CHECK(f.takeStale() == 0);
    REQUIRE(f.popLine(line, len));
    CHECK(std::string(line, len) == "@tandem 1 hello");
  }
  SUBCASE("takeAsk counts down") {
    feed("ab");
    CHECK(f.takeAsk());
    CHECK(f.takeAsk());
    CHECK_FALSE(f.takeAsk());
  }
}

TEST_CASE("parsing commands") {
  Command c;
  CHECK(parseCommand("@tandem hello", c) == ParseError::None);
  CHECK(std::string(c.id) == "-");
  CHECK(c.verb == "hello");
  CHECK(c.args.empty());

  CHECK(parseCommand("@tandem 42 text  two  spaces ", c) == ParseError::None);
  CHECK(std::string(c.id) == "42");
  CHECK(c.verb == "text");
  CHECK(c.args == " two  spaces ");

  CHECK(parseCommand("@tandem 12345678 sync 50", c) == ParseError::None);
  CHECK(c.args == "50");
  CHECK(parseCommand("@tandem 123456789 hello", c) == ParseError::BadId);
  CHECK(parseCommand("@tandem 12a hello", c) == ParseError::BadId);
  CHECK(parseCommand("@tandemx hello", c) == ParseError::NotTandem);
  CHECK(parseCommand("@other hello", c) == ParseError::NotTandem);
  CHECK(parseCommand("@tandem", c) == ParseError::NoVerb);
  CHECK(parseCommand("@tandem 7", c) == ParseError::NoVerb);
}

TEST_CASE("key names are the key script's") {
  KeyEvent e;
  for (const auto& entry : std::vector<std::pair<std::string, KeyEvent>>{
           {"enter", namedKey(Key::Enter)},
           {"esc", namedKey(Key::Escape)},
           {"escape", namedKey(Key::Escape)},
           {"up", namedKey(Key::Up)},
           {"down", namedKey(Key::Down)},
           {"left", namedKey(Key::Left)},
           {"right", namedKey(Key::Right)},
           {"tab", namedKey(Key::Tab)},
           {"bksp", namedKey(Key::Backspace)},
           {"backspace", namedKey(Key::Backspace)},
           {"space", characterKey(' ')},
       }) {
    CAPTURE(entry.first);
    REQUIRE(keyFromWord(entry.first, e));
    CHECK(same(e, entry.second));
  }
  CHECK_FALSE(keyFromWord("Enter", e));
  CHECK_FALSE(keyFromWord("a", e));
}

TEST_CASE("rawEvent is the inverse of decodeKeyEvent on every key of the grid") {
  for (int y = 0; y < kGridRows; ++y) {
    for (int x = 0; x < kGridColumns; ++x) {
      for (bool pressed : {true, false}) {
        CAPTURE(x);
        CAPTURE(y);
        const auto t = decodeKeyEvent(rawEvent(x, y, pressed));
        REQUIRE(t.has_value());
        CHECK(t->x == x);
        CHECK(t->y == y);
        CHECK(t->pressed == pressed);
      }
    }
  }
}

TEST_CASE("every printable character and named key has a plan that types exactly it") {
  std::vector<KeyEvent> wanted;
  for (char c = 0x20; c <= 0x7E; ++c) wanted.push_back(characterKey(c));
  for (Key k : {Key::Enter, Key::Backspace, Key::Escape, Key::Tab, Key::Up, Key::Down, Key::Left, Key::Right}) {
    wanted.push_back(namedKey(k));
  }
  for (const KeyEvent& e : wanted) {
    CAPTURE(static_cast<int>(e.key));
    CAPTURE(e.ch);
    KeyPlan plan;
    REQUIRE(planKey(e, m5keymap::codesAt, plan));
    Pipeline p;
    for (int i = 0; i < plan.count; ++i) p.raw(plan.raw[i]);
    REQUIRE(p.events.size() == 1);
    CHECK(same(p.events[0], e));
  }
}

TEST_CASE("plans use the key a person would press") {
  KeyPlan plan;
  // A lowercase letter alone; uppercase with Shift; arrows and Escape with Fn.
  REQUIRE(planKey(characterKey('a'), m5keymap::codesAt, plan));
  CHECK(plan.count == 2);
  REQUIRE(planKey(characterKey('A'), m5keymap::codesAt, plan));
  CHECK(plan.count == 4);
  CHECK(plan.raw[0] == rawEvent(1, 2, true));  // Shift down first
  CHECK(plan.raw[3] == rawEvent(1, 2, false));
  REQUIRE(planKey(namedKey(Key::Up), m5keymap::codesAt, plan));
  CHECK(plan.count == 4);
  CHECK(plan.raw[0] == rawEvent(0, 2, true));  // Fn
  CHECK(plan.raw[1] == rawEvent(11, 2, true));  // ';'
  REQUIRE(planKey(namedKey(Key::Enter), m5keymap::codesAt, plan));
  CHECK(plan.count == 2);
  CHECK(plan.raw[0] == rawEvent(13, 2, true));
  // '(' is Shift+9, never the Enter key, whose codes are also 0x28.
  REQUIRE(planKey(characterKey('('), m5keymap::codesAt, plan));
  CHECK(plan.raw[1] == rawEvent(9, 0, true));
  // '*' and '+' share codes with Backspace and Tab.
  REQUIRE(planKey(characterKey('*'), m5keymap::codesAt, plan));
  CHECK(plan.raw[1] == rawEvent(8, 0, true));
  REQUIRE(planKey(characterKey('+'), m5keymap::codesAt, plan));
  CHECK(plan.raw[1] == rawEvent(12, 0, true));
}

TEST_CASE("the frame encoder round-trips and splits into whole chunks") {
  auto check = [](const std::vector<std::uint16_t>& px) {
    std::size_t encoded = 0;
    const auto chunks = encodeAll(px, &encoded);
    std::string all;
    for (std::size_t i = 0; i < chunks.size(); ++i) {
      if (i + 1 < chunks.size()) CHECK(chunks[i].size() == 192);  // the spec's value, not the header's
      all += chunks[i];
    }
    const auto bytes = fromBase64(all);
    CHECK(bytes.size() == encoded);
    CHECK(decodeRle16(bytes) == pixelBytes(px));
  };
  SUBCASE("a flat frame, the size of the screen") {
    std::vector<std::uint16_t> px(240 * 135, 0x18E3);
    std::size_t encoded = 0;
    encodeAll(px, &encoded);
    CHECK(encoded == (240 * 135 + 128) / 129 * 3);  // runs of 129, 3 bytes each
    check(px);
  }
  SUBCASE("alternating pixels are all literals") {
    std::vector<std::uint16_t> px(1000);
    for (std::size_t i = 0; i < px.size(); ++i) px[i] = i % 2 ? 0xFFFF : 0x0000;
    std::size_t encoded = 0;
    encodeAll(px, &encoded);
    CHECK(encoded == 1000 * 2 + (1000 + 127) / 128);  // every pixel literal, a header per 128
    check(px);
  }
  SUBCASE("mixed runs and literals at the packet limits") {
    std::vector<std::uint16_t> px;
    for (int n : {1, 2, 3, 128, 129, 130, 257, 1}) {
      for (int i = 0; i < n; ++i) px.push_back(static_cast<std::uint16_t>(0x1000 + n));
    }
    for (int i = 0; i < 300; ++i) px.push_back(static_cast<std::uint16_t>(i * 7919));
    check(px);
  }
  SUBCASE("pseudo-random noise") {
    std::vector<std::uint16_t> px(240 * 135);
    std::uint32_t s = 20261220;
    for (auto& p : px) {
      s = s * 1664525u + 1013904223u;
      p = static_cast<std::uint16_t>((s >> 16) & 0x7);  // few values: short runs
    }
    check(px);
  }
  SUBCASE("a single pixel and nothing") {
    check({0xFFFF});
    FrameEncoder enc;
    enc.start(nullptr, 0);
    char buf[200];
    CHECK(enc.nextChunk(buf, sizeof buf) == 0);
    CHECK(enc.done());
  }
}

// ---- the session against a fake device ---------------------------------------

namespace {

// The USB port: `space` bytes of room per loop pass (the transmit buffer
// drains between passes).
struct FakeSink final : LineSink {
  std::size_t space = 4096;
  std::size_t used = 0;
  std::string written;
  std::vector<std::string> writes;
  std::size_t room() override { return space > used ? space - used : 0; }
  void write(const char* data, std::size_t size) override {
    REQUIRE(size <= room());
    // Every write is one whole line: at most 256 bytes, ending in '\n', with
    // the spec's prefix, and never the internal-error fallback.
    REQUIRE(size <= 256);
    REQUIRE(size > 0);
    REQUIRE(data[size - 1] == '\n');
    REQUIRE(std::string_view(data, size).rfind("[tandem] test ", 0) == 0);
    REQUIRE(std::string_view(data, size).find(" err - internal") == std::string_view::npos);
    used += size;
    writes.emplace_back(data, size);
    written.append(data, size);
  }
  std::vector<std::string> lines() const {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < written.size()) {
      const std::size_t end = written.find('\n', at);
      REQUIRE(end != std::string::npos);
      out.push_back(written.substr(at, end - at));
      at = end + 1;
    }
    return out;
  }
};

struct FakeTarget final : Target {
  std::string text = "Title\nrow [one]\n\nfooter";
  ScreenSource source = ScreenSource::Game;
  bool haveGame = true;
  tandem::GameSnapshot snap;
  std::vector<std::uint16_t> pixels = std::vector<std::uint16_t>(240 * 135, 0x1234);
  bool pending = false;
  std::uint32_t presents = 3;
  bool adapter = false;
  int width = 240, height = 135, displayWidth = 240, displayHeight = 135;
  CodesAt map = m5keymap::codesAt;
  std::string fw = "0.1.0-test+gabc1234";
  bool maxMemory = false;
  std::vector<Cue> cues;
  const char* firmware() override { return fw.c_str(); }
  std::uint32_t bootId() override { return 0x0badf00d; }
  const char* resetReason() override { return "usb"; }
  const char* mode() override { return haveGame ? "playing" : "error"; }
  CodesAt keyMap() override { return map; }
  ScreenSource screen(char* out, std::size_t cap, std::size_t& len) override {
    len = text.size() < cap ? text.size() : cap;
    std::memcpy(out, text.data(), len);
    return source;
  }
  bool snapshot(tandem::GameSnapshot& out) override {
    if (!haveGame) return false;
    out = snap;
    return true;
  }
  FrameInfo frame() override {
    FrameInfo f;
    f.pixels = pixels.empty() ? nullptr : pixels.data();
    f.count = pixels.size();
    f.width = width;
    f.height = height;
    f.displayWidth = displayWidth;
    f.displayHeight = displayHeight;
    f.pending = pending;
    f.presents = presents;
    f.adapterOnPanel = adapter;
    return f;
  }
  Memory memory() override {
    Memory m;
    m.readings.heapTotal = 300000;
    m.readings.heapFree = 200000;
    m.readings.heapLargest = 100000;
    m.readings.heapMin = 150000;
    m.readings.stackFreeMin = 3000;
    m.uptimeMs = 1234;
    m.stackSize = 16384;
    m.heapStart = 0x3fc9c920;
    if (maxMemory) {
      m.readings.heapTotal = m.readings.heapFree = m.readings.heapLargest = m.readings.heapMin = 0xFFFFFFFF;
      m.readings.stackFreeMin = m.readings.flashRefused = m.readings.formatsRefused = 0xFFFFFFFF;
      m.uptimeMs = m.stackSize = m.heapStart = 0xFFFFFFFF;
    }
    return m;
  }
  std::size_t takeCues(Cue* out, std::size_t capacity) override {
    std::size_t n = 0;
    for (; n < cues.size() && n < capacity; ++n) out[n] = cues[n];
    cues.clear();
    return n;
  }
};

struct Rig {
  FakeTarget target;
  FakeSink sink;
  Session session{target, sink};
  std::uint32_t now = 1000;

  void send(std::string_view s) {
    for (char c : s) session.feed(static_cast<std::uint8_t>(c), now);
  }
  // One loop pass: an engine event, then a raw event (as the keyboard poll
  // would take it), then the session's turn.
  void pass(std::vector<KeyEvent>* events = nullptr, std::vector<std::uint8_t>* raws = nullptr) {
    sink.used = 0;
    KeyEvent e;
    if (session.nextEvent(e) && events) events->push_back(e);
    std::uint8_t r;
    if (session.nextRaw(r) && raws) raws->push_back(r);
    session.afterPass(now);
    now += 5;
  }
  std::vector<std::string> run(int passes = 1) {
    for (int i = 0; i < passes; ++i) pass();
    return sink.lines();
  }
};

}  // namespace

TEST_CASE("session: hello names the protocol, the build and the boot") {
  Rig rig;
  rig.send("@tandem 1 hello\n");
  const auto lines = rig.run();
  REQUIRE(lines.size() == 1);
  CHECK(lines[0] ==
        "[tandem] test 1 ok hello proto=2 fw=0.1.0-test+gabc1234 boot=0badf00d reset=usb mode=playing up_ms=1000");
}

TEST_CASE("session: a bad line gets one err line and nothing else happens") {
  Rig rig;
  for (const char* line : {"@tandem 5 frobnicate\n", "@nope\n", "@tandem 99999999999 hello\n", "@tandem\n"}) {
    rig.send(line);
    rig.pass();
  }
  const auto lines = rig.sink.lines();
  REQUIRE(lines.size() == 4);
  CHECK(lines[0] == "[tandem] test 5 err frobnicate unknown-verb");
  CHECK(lines[1] == "[tandem] test - err - not-tandem");
  CHECK(lines[2] == "[tandem] test - err - bad-id");
  CHECK(lines[3] == "[tandem] test - err - no-verb");
  CHECK(rig.session.asks() == 0);
}

TEST_CASE("session: immediate commands queued together are all answered in one pass") {
  Rig rig;
  rig.send("@tandem 1 hello\n@tandem 2 frame\n");
  const auto lines = rig.run();
  REQUIRE(lines.size() == 2);
  CHECK(lines[0].rfind("[tandem] test 1 ok hello", 0) == 0);
  CHECK(lines[1].rfind("[tandem] test 2 ok frame", 0) == 0);
}

TEST_CASE("session: non-command bytes still ask for a status report") {
  Rig rig;
  rig.send("\n");
  rig.send("@tandem hello\n");
  CHECK(rig.session.asks() == 1);
  CHECK(rig.session.takeAsk());
  CHECK_FALSE(rig.session.takeAsk());
}

TEST_CASE("session: key delivers its raw events one per pass, then answers") {
  Rig rig;
  rig.send("@tandem 7 key down enter\n");
  std::vector<std::uint8_t> raws;
  rig.pass(nullptr, &raws);  // starts the command
  CHECK(rig.sink.lines().empty());
  for (int i = 0; i < 20 && rig.sink.lines().empty(); ++i) rig.pass(nullptr, &raws);
  // Fn, '.', '.' up, Fn up; Enter down, Enter up.
  REQUIRE(raws.size() == 6);
  Pipeline p;
  for (auto r : raws) p.raw(r);
  REQUIRE(p.events.size() == 2);
  CHECK(same(p.events[0], namedKey(Key::Down)));
  CHECK(same(p.events[1], namedKey(Key::Enter)));
  const auto lines = rig.sink.lines();
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].rfind("[tandem] test 7 ok key items=2 steps=6 ms=", 0) == 0);
  // The answer comes on the pass that delivered the last event.
  CHECK(lines[0] == "[tandem] test 7 ok key items=2 steps=6 ms=30");
}

TEST_CASE("session: text types each character through the keyboard path") {
  Rig rig;
  rig.send("@tandem text Fern 3!\n");
  std::vector<std::uint8_t> raws;
  for (int i = 0; i < 40; ++i) rig.pass(nullptr, &raws);
  Pipeline p;
  for (auto r : raws) p.raw(r);
  std::string typed;
  for (const auto& e : p.events) {
    REQUIRE(e.key == Key::Character);
    typed += e.ch;
  }
  CHECK(typed == "Fern 3!");
  const auto lines = rig.sink.lines();
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].rfind("[tandem] test - ok text items=7 steps=", 0) == 0);
}

TEST_CASE("session: ekey and etext go to the engine directly, one event per pass") {
  Rig rig;
  rig.send("@tandem 3 ekey up esc\n@tandem 4 etext ab\n");
  std::vector<KeyEvent> events;
  std::vector<std::uint8_t> raws;
  for (int i = 0; i < 10; ++i) rig.pass(&events, &raws);
  CHECK(raws.empty());
  REQUIRE(events.size() == 4);
  CHECK(same(events[0], namedKey(Key::Up)));
  CHECK(same(events[1], namedKey(Key::Escape)));
  CHECK(same(events[2], characterKey('a')));
  CHECK(same(events[3], characterKey('b')));
  const auto lines = rig.sink.lines();
  REQUIRE(lines.size() == 2);
  CHECK(lines[0] == "[tandem] test 3 ok ekey items=2 steps=2 ms=10");
  CHECK(lines[1].rfind("[tandem] test 4 ok etext items=2 steps=2", 0) == 0);
}

TEST_CASE("session: a bad item rejects the whole command before any key goes out") {
  Rig rig;
  std::vector<std::uint8_t> raws;
  std::vector<KeyEvent> events;
  SUBCASE("an unknown key name") {
    rig.send("@tandem 1 key down sideways enter\n");
    for (int i = 0; i < 5; ++i) rig.pass(&events, &raws);
    CHECK(rig.sink.lines() == std::vector<std::string>{"[tandem] test 1 err key unknown-key detail=sideways"});
  }
  SUBCASE("a character a game never accepts") {
    rig.send("@tandem 2 etext ok\x01no\n");
    for (int i = 0; i < 5; ++i) rig.pass(&events, &raws);
    CHECK(rig.sink.lines() == std::vector<std::string>{"[tandem] test 2 err etext bad-char"});
  }
  SUBCASE("a raw byte that isn't hex") {
    rig.send("@tandem 3 raw 9f zz\n");
    for (int i = 0; i < 5; ++i) rig.pass(&events, &raws);
    CHECK(rig.sink.lines() == std::vector<std::string>{"[tandem] test 3 err raw bad-hex detail=zz"});
  }
  SUBCASE("nothing to type") {
    rig.send("@tandem 4 key\n");
    for (int i = 0; i < 5; ++i) rig.pass(&events, &raws);
    CHECK(rig.sink.lines() == std::vector<std::string>{"[tandem] test 4 err key bad-args"});
  }
  CHECK(raws.empty());
  CHECK(events.empty());
}

TEST_CASE("session: raw injects the given bytes in order") {
  Rig rig;
  rig.send("@tandem raw 9f 1f 0x83 03\n");
  std::vector<std::uint8_t> raws;
  for (int i = 0; i < 10; ++i) rig.pass(nullptr, &raws);
  CHECK(raws == std::vector<std::uint8_t>{0x9f, 0x1f, 0x83, 0x03});
  CHECK(rig.sink.lines().back().rfind("[tandem] test - ok raw items=4 steps=4", 0) == 0);
}

TEST_CASE("session: screen sends one escaped line per row, then the hash") {
  Rig rig;
  rig.send("@tandem 9 screen\n");
  const auto lines = rig.run();
  REQUIRE(lines.size() == 5);
  CHECK(lines[0] == "[tandem] test 9 line 0 Title");
  CHECK(lines[1] == "[tandem] test 9 line 1 row \\x5bone]");
  CHECK(lines[2] == "[tandem] test 9 line 2 ");
  CHECK(lines[3] == "[tandem] test 9 line 3 footer");
  char expected[128];
  std::snprintf(expected, sizeof expected, "[tandem] test 9 ok screen source=game rows=4 hash=%016llx",
                static_cast<unsigned long long>(fnv1a64(rig.target.text.data(), rig.target.text.size())));
  CHECK(lines[4] == expected);
}

TEST_CASE("session: the adapter's screens and no screen at all") {
  Rig rig;
  rig.target.source = ScreenSource::Adapter;
  rig.target.text = "No SD card\nInsert a FAT32 microSD card with";
  rig.send("@tandem screen\n");
  auto lines = rig.run();
  REQUIRE(lines.size() == 3);
  CHECK(lines[2].rfind("[tandem] test - ok screen source=adapter rows=2 ", 0) == 0);
  rig.target.source = ScreenSource::None;
  rig.target.text.clear();
  rig.send("@tandem screen\n");
  lines = rig.run();
  REQUIRE(lines.size() == 4);
  CHECK(lines[3].rfind("[tandem] test - ok screen source=none rows=0 ", 0) == 0);
}

TEST_CASE("session: state lists the snapshot") {
  Rig rig;
  rig.target.snap.screen = "scene";
  rig.target.snap.roleId = "gardener";
  rig.target.snap.sceneId = "greenhouse";
  rig.target.snap.adventureDir = "my adventure";
  rig.target.snap.flags = {"greenhouse_open"};
  rig.target.snap.items = {"watering_can"};
  rig.send("@tandem 2 state\n");
  const auto lines = rig.run();
  REQUIRE(lines.size() == 4);
  CHECK(lines[0] == "[tandem] test 2 adventure my adventure");
  CHECK(lines[1] == "[tandem] test 2 flag greenhouse_open");
  CHECK(lines[2] == "[tandem] test 2 item watering_can");
  CHECK(lines[3] == "[tandem] test 2 ok state screen=scene role=gardener scene=greenhouse flags=1 items=1");
  rig.target.haveGame = false;
  rig.send("@tandem 3 state\n");
  CHECK(rig.run().back() == "[tandem] test 3 err state no-game detail=error");
}

TEST_CASE("session: frame reports the hash and what the panel shows") {
  Rig rig;
  rig.target.pending = true;
  rig.target.adapter = true;
  rig.send("@tandem 4 frame\n");
  const auto lines = rig.run();
  char expected[160];
  std::snprintf(expected, sizeof expected,
                "[tandem] test 4 ok frame hash=%016llx w=240 h=135 pending=1 presents=3 panel=adapter disp_w=240 "
                "disp_h=135",
                static_cast<unsigned long long>(frameHash(rig.target.pixels.data(), rig.target.pixels.size())));
  REQUIRE(lines.size() == 1);
  CHECK(lines[0] == expected);
}

TEST_CASE("session: sync waits until the frame is current, or times out") {
  Rig rig;
  rig.target.pending = true;
  rig.send("@tandem 1 sync 50 0\n");
  rig.run(4);
  CHECK(rig.sink.lines().empty());
  rig.target.pending = false;
  auto lines = rig.run();
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].rfind("[tandem] test 1 ok sync ms=20 frame=", 0) == 0);

  rig.target.pending = true;
  rig.send("@tandem 2 sync 50\n");
  lines = rig.run(20);
  REQUIRE(lines.size() == 2);
  CHECK(lines[1] == "[tandem] test 2 err sync timeout detail=50ms");

  for (const char* bad : {"0", "60001", "x", "10 60001", "10 20 30"}) {
    CAPTURE(bad);
    rig.sink.written.clear();
    rig.send(std::string("@tandem 3 sync ") + bad + "\n");
    lines = rig.run();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == std::string("[tandem] test 3 err sync bad-args detail=") +
                          (std::string(bad) == "10 20 30" ? "10\\x2020\\x2030" :
                           std::string(bad) == "10 60001" ? "10\\x2060001" : bad));
  }
}

TEST_CASE("session: sync waits for frames to stop, as at the end of a typewriter reveal") {
  Rig rig;
  rig.send("@tandem 1 sync 1000 30\n");
  rig.pass();  // starts at 1000
  for (int i = 0; i < 5; ++i) {  // a frame pushed on each pass until 1025
    ++rig.target.presents;
    rig.pass();
  }
  // Still from 1025: answered on the first pass at least 30 ms later.
  const auto lines = rig.run(10);
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].rfind("[tandem] test 1 ok sync ms=55 ", 0) == 0);
  CHECK(lines[0].find(" presents=8") != std::string::npos);
}

TEST_CASE("session: dump streams the frame in chunks that decode to it exactly") {
  Rig rig;
  for (std::size_t i = 0; i < rig.target.pixels.size(); ++i) {
    rig.target.pixels[i] = static_cast<std::uint16_t>((i / 240) % 3 == 0 ? 0xFFFF : (i % 17) * 0x0841);
  }
  rig.send("@tandem 6 dump\n");
  const auto lines = rig.run(100);
  REQUIRE(lines.size() >= 2);
  std::string b64;
  std::size_t seq = 0;
  for (std::size_t i = 0; i + 1 < lines.size(); ++i) {
    const std::string prefix = "[tandem] test 6 dump " + std::to_string(seq++) + " ";
    REQUIRE(lines[i].rfind(prefix, 0) == 0);
    CHECK(lines[i].size() <= kMaxOutLine);
    b64 += lines[i].substr(prefix.size());
  }
  const auto bytes = fromBase64(b64);
  CHECK(decodeRle16(bytes) == pixelBytes(rig.target.pixels));
  char expected[200];
  std::snprintf(expected, sizeof expected,
                "[tandem] test 6 ok dump fmt=rgb565le enc=rle16 w=240 h=135 bytes=%zu chunks=%zu hash=%016llx "
                "panel=engine",
                bytes.size(), seq,
                static_cast<unsigned long long>(frameHash(rig.target.pixels.data(), rig.target.pixels.size())));
  CHECK(lines.back() == expected);
}

TEST_CASE("session: a frame that changes during a dump is reported, not sent as one") {
  Rig rig;
  rig.sink.space = Session::kStatusHeadroom + 300;  // about one chunk per pass, so the dump spans passes
  for (std::size_t i = 0; i < rig.target.pixels.size(); ++i) {
    rig.target.pixels[i] = static_cast<std::uint16_t>(i * 31);  // noise: many chunks
  }
  rig.send("@tandem 8 dump\n");
  rig.run(3);
  rig.target.pixels[0] ^= 1;  // a render between passes
  const auto lines = rig.run(2000);
  CHECK(lines.back() == "[tandem] test 8 err dump changed");
}

TEST_CASE("session: lines are written whole, only when the port has room for all of one") {
  Rig rig;
  rig.sink.space = Session::kStatusHeadroom + 10;
  rig.send("@tandem 1 hello\n");
  rig.run(5);
  CHECK(rig.sink.writes.empty());
  rig.sink.space = Session::kStatusHeadroom + 300;
  rig.run();
  REQUIRE(rig.sink.writes.size() == 1);
  CHECK(rig.sink.writes[0].back() == '\n');
  CHECK(rig.sink.writes[0].rfind("[tandem] test 1 ok hello ", 0) == 0);
}

TEST_CASE("session: one command at a time, in order") {
  Rig rig;
  rig.target.pending = true;
  rig.send("@tandem 1 sync 1000 0\n@tandem 2 hello\n");
  rig.run(3);
  CHECK(rig.sink.lines().empty());  // hello waits behind the sync
  rig.target.pending = false;
  const auto lines = rig.run(2);
  REQUIRE(lines.size() == 2);
  CHECK(lines[0].rfind("[tandem] test 1 ok sync", 0) == 0);
  CHECK(lines[1].rfind("[tandem] test 2 ok hello", 0) == 0);
}

TEST_CASE("session: framing problems are reported as their own err lines") {
  Rig rig;
  rig.target.pending = true;
  rig.send("@tandem 1 sync 1000 0\n");
  rig.pass();
  rig.send("@tandem 2 hello\n@tandem 3 hello\n@tandem 4 hello\n");  // two fit the queue
  rig.send("@" + std::string(kMaxLine + 1, 'x') + "\n");
  rig.target.pending = false;
  const auto lines = rig.run(6);
  REQUIRE(lines.size() == 5);
  CHECK(lines[0].rfind("[tandem] test 1 ok sync", 0) == 0);
  CHECK(lines[1] == "[tandem] test - err - line-too-long detail=1");
  CHECK(lines[2] == "[tandem] test - err - busy detail=1");
  CHECK(lines[3].rfind("[tandem] test 2 ok hello", 0) == 0);
  CHECK(lines[4].rfind("[tandem] test 3 ok hello", 0) == 0);
}

TEST_CASE("session: mem and cues") {
  Rig rig;
  rig.target.cues = {Cue::Move, Cue::Select};
  rig.send("@tandem 1 mem\n@tandem 2 cues\n");
  auto lines = rig.run(2);
  REQUIRE(lines.size() == 2);
  CHECK(lines[0] ==
        "[tandem] test 1 ok mem up_ms=1234 heap_total=300000 heap_free=200000 heap_largest=100000 heap_min=150000 "
        "stack_size=16384 stack_free_min=3000 flash_refused=0 formats_refused=0 heap_start=3fc9c920");
  CHECK(lines[1] == "[tandem] test 2 ok cues n=2 list=move,select");
  rig.send("@tandem 3 cues\n");
  lines = rig.run();
  CHECK(lines.back() == "[tandem] test 3 ok cues n=0 list=-");
}

TEST_CASE("session: reset answers, then asks for the restart once the answer is out, and takes no more commands") {
  Rig rig;
  rig.sink.space = 0;
  rig.send("@tandem 1 reset\n");
  rig.run(3);
  CHECK_FALSE(rig.session.restartDue(rig.now + 10000));  // not before the answer is written
  rig.sink.space = Session::kStatusHeadroom + 300;
  const std::uint32_t written = rig.now;
  rig.run();
  CHECK(rig.sink.lines() == std::vector<std::string>{"[tandem] test 1 ok reset delay_ms=300"});
  CHECK_FALSE(rig.session.restartDue(written + 299));
  CHECK(rig.session.restartDue(written + 300));
  rig.send("@tandem 2 hello\n");
  rig.run(3);
  CHECK(rig.sink.lines().size() == 1);
}

namespace {

tandem::cardputer::KeyCodes noKeys(int, int) { return tandem::cardputer::KeyCodes{}; }

std::string terminalOf(const std::vector<std::string>& lines) { return lines.empty() ? "" : lines.back(); }

}  // namespace

TEST_CASE("session: help lists every verb") {
  Rig rig;
  rig.send("@tandem 1 help\n");
  CHECK(terminalOf(rig.run()) ==
        "[tandem] test 1 ok help verbs=hello,key,text,raw,ekey,etext,screen,frame,dump,sync,state,mem,cues,reset,help");
}

TEST_CASE("session: at most 48 items per command") {
  Rig rig;
  rig.send("@tandem 1 etext " + std::string(48, 'a') + "\n");
  auto lines = rig.run(60);
  CHECK(terminalOf(lines) == "[tandem] test 1 ok etext items=48 steps=48 ms=240");
  rig.send("@tandem 2 etext " + std::string(49, 'a') + "\n");
  lines = rig.run();
  CHECK(terminalOf(lines) == "[tandem] test 2 err etext too-many");
  std::string raw = "@tandem 3 raw";
  for (int i = 0; i < 49; ++i) raw += " 81";
  REQUIRE(raw.size() <= 160);
  rig.send(raw + "\n");
  CHECK(terminalOf(rig.run()) == "[tandem] test 3 err raw too-many");
}

TEST_CASE("session: a key with no route on the device's keymap is rejected") {
  Rig rig;
  rig.target.map = noKeys;
  rig.send("@tandem 1 key enter\n");
  CHECK(terminalOf(rig.run()) == "[tandem] test 1 err key no-route");
  rig.send("@tandem 2 text a\n");
  CHECK(terminalOf(rig.run()) == "[tandem] test 2 err text no-route");
  rig.send("@tandem 3 ekey enter\n");  // the engine seam needs no route
  CHECK(terminalOf(rig.run(3)).rfind("[tandem] test 3 ok ekey items=1 ", 0) == 0);
}

TEST_CASE("session: no frame buffer") {
  Rig rig;
  rig.target.pixels.clear();
  rig.send("@tandem 1 frame\n");
  CHECK(terminalOf(rig.run()) == "[tandem] test 1 err frame no-frame");
  rig.send("@tandem 2 dump\n");
  CHECK(terminalOf(rig.run()) == "[tandem] test 2 err dump no-frame");
}

TEST_CASE("session: screen marks a capture it had to cut") {
  Rig rig;
  rig.target.text = std::string(800, 'x');  // more than the 768-byte capture
  rig.send("@tandem 1 screen\n");
  const auto t = terminalOf(rig.run(20));
  CHECK(t.rfind("[tandem] test 1 ok screen source=game rows=1 hash=", 0) == 0);
  CHECK(t.find(" truncated=1") != std::string::npos);
  rig.target.text = std::string(700, 'x');
  rig.send("@tandem 2 screen\n");
  CHECK(terminalOf(rig.run(20)).find("truncated") == std::string::npos);
}

TEST_CASE("session: state marks rows it had to leave out") {
  Rig rig;
  rig.target.snap.screen = "scene";
  for (int i = 0; i < 100; ++i) rig.target.snap.flags.push_back("flag_with_a_long_name_number_" + std::to_string(i));
  rig.send("@tandem 1 state\n");
  const auto lines = rig.run(40);
  const auto t = terminalOf(lines);
  CHECK(t.find(" flags=100 ") != std::string::npos);
  CHECK(t.find(" truncated=1") != std::string::npos);
  CHECK(lines.size() < 101);  // adventure, the flags that fit, the terminal line
}

TEST_CASE("session: the longest fields still make whole lines, cut with a marker") {
  Rig rig;
  rig.target.snap.screen = std::string(40, 's');
  rig.target.snap.roleId = std::string(100, 'r');
  rig.target.snap.sceneId = std::string(100, 'c');
  rig.target.snap.flags.resize(3);
  rig.send("@tandem 12345678 state\n");
  auto t = terminalOf(rig.run(5));
  CHECK(t.rfind("[tandem] test 12345678 ok state screen=", 0) == 0);
  // The fields' widths (23, 65, 65 characters) keep the line within 256
  // bytes even with ten-digit counts.
  CHECK(t == "[tandem] test 12345678 ok state screen=" + std::string(21, 's') + "\\~ role=" + std::string(63, 'r') +
                 "\\~ scene=" + std::string(63, 'c') + "\\~ flags=3 items=0");

  rig.target.maxMemory = true;
  rig.send("@tandem 12345678 mem\n");
  t = terminalOf(rig.run());
  CHECK(t.rfind("[tandem] test 12345678 ok mem up_ms=4294967295 ", 0) == 0);
  CHECK(t.find(" heap_start=ffffffff") != std::string::npos);

  rig.target.fw = std::string(80, 'v');
  rig.send("@tandem 12345678 hello\n");
  t = terminalOf(rig.run());
  CHECK(t.find(" fw=" + std::string(46, 'v') + "\\~ boot=") != std::string::npos);
}

TEST_CASE("session: an error's verb and detail are cut with a marker") {
  Rig rig;
  rig.send("@tandem 1 abcdefghijklmnopqrstuvwxyz\n");
  CHECK(terminalOf(rig.run()) == "[tandem] test 1 err abcdefghijklmn\\~ unknown-verb");
  rig.send("@tandem 2 sync " + std::string(100, '9') + "\n");
  CHECK(terminalOf(rig.run()) == "[tandem] test 2 err sync bad-args detail=" + std::string(62, '9') + "\\~");
  rig.send(std::string("@tandem 3 ") + std::string(40, '\x01') + "\n");  // escaped 4 to 1
  CHECK(terminalOf(rig.run()) == "[tandem] test 3 err \\x01\\x01\\x01\\~ unknown-verb");
  rig.send(std::string("@tandem 4 raw ") + std::string(60, '\x02') + "\n");
  const auto t = terminalOf(rig.run());
  CHECK(t.rfind("[tandem] test 4 err raw bad-hex detail=\\x02", 0) == 0);
  // Whole escapes only: 15 of 4 characters, then the 2-character marker.
  CHECK(t.size() == std::string("[tandem] test 4 err raw bad-hex detail=").size() + 15 * 4 + 2);
  CHECK(t.substr(t.size() - 2) == "\\~");
}

TEST_CASE("session: a stale unfinished line is dropped and reported") {
  Rig rig;
  rig.send("@tandem 1 hel");  // a host that stopped mid-line
  rig.run(100);              // 500 ms of passes
  rig.send("@tandem 2 hello\n");
  const auto lines = rig.run(2);
  REQUIRE(lines.size() == 2);
  CHECK(lines[0] == "[tandem] test - err - stale detail=1");
  CHECK(lines[1].rfind("[tandem] test 2 ok hello proto=2 ", 0) == 0);
}

TEST_CASE("session: a frame that changes and changes back during a dump is still reported") {
  Rig rig;
  rig.sink.space = Session::kStatusHeadroom + 300;
  for (std::size_t i = 0; i < rig.target.pixels.size(); ++i) {
    rig.target.pixels[i] = static_cast<std::uint16_t>(i * 31);
  }
  rig.send("@tandem 8 dump\n");
  rig.run(3);
  rig.target.pixels[0] ^= 1;  // frame B pushed
  ++rig.target.presents;
  rig.run(2);
  rig.target.pixels[0] ^= 1;  // frame A again: the same hash as at the start
  ++rig.target.presents;
  CHECK(terminalOf(rig.run(2000)) == "[tandem] test 8 err dump changed");
}

TEST_CASE("session: frame, dump and sync report the buffer's and the panel's real sizes and source") {
  Rig rig;
  rig.target.width = 135;  // a rotation regression: same pixels, other shape
  rig.target.height = 240;
  rig.target.displayWidth = 135;
  rig.target.displayHeight = 240;
  rig.target.adapter = true;
  rig.send("@tandem 1 frame\n");
  auto t = terminalOf(rig.run());
  CHECK(t.find(" w=135 h=240 ") != std::string::npos);
  CHECK(t.find(" panel=adapter disp_w=135 disp_h=240") != std::string::npos);
  rig.send("@tandem 2 dump\n");
  t = terminalOf(rig.run(50));
  CHECK(t.find(" w=135 h=240 ") != std::string::npos);
  CHECK(t.size() > 13);
  CHECK(t.substr(t.size() - 14) == " panel=adapter");
  rig.send("@tandem 3 sync 1000 0\n");
  t = terminalOf(rig.run(2));
  CHECK(t.rfind("[tandem] test 3 ok sync ", 0) == 0);
  CHECK(t.substr(t.size() - 14) == " panel=adapter");
  rig.target.adapter = false;
  rig.send("@tandem 4 sync 1000 0\n");
  t = terminalOf(rig.run(2));
  CHECK(t.substr(t.size() - 13) == " panel=engine");
}

TEST_CASE("session: protocol lines always leave 512 bytes for status lines") {
  Rig rig;
  rig.send("@tandem 1 hello\n");
  rig.sink.space = 4096;
  const auto expected = rig.run();
  REQUIRE(expected.size() == 1);
  const std::size_t len = expected[0].size() + 1;

  Rig tight;
  tight.sink.space = 512 + len - 1;  // the spec's 512, not the header's constant
  tight.send("@tandem 1 hello\n");
  tight.run(3);
  CHECK(tight.sink.writes.empty());
  tight.sink.space = 512 + len;
  tight.run();
  CHECK(tight.sink.writes.size() == 1);
}

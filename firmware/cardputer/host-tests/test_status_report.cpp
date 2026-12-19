#include <doctest.h>

#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "status_report.hpp"

using tandem::cardputer::DeviceReadings;
using tandem::cardputer::DurationWindow;
using tandem::cardputer::formatStatusLine;
using tandem::cardputer::LineSink;
using tandem::cardputer::StatusEvent;
using tandem::cardputer::StatusReporter;
using tandem::cardputer::StatusSample;

namespace {

// The serial port: takes a line only if it has room, like the firmware's
// adapter promises. Writing more than the room would block on the device.
struct FakeSink final : LineSink {
  std::size_t free = 1 << 20;
  std::vector<std::string> lines;
  bool overrun = false;

  std::size_t room() override { return free; }
  void write(const char* data, std::size_t size) override {
    if (size > free) overrun = true;
    lines.emplace_back(data, size);
  }
};

DeviceReadings g_readings;
DeviceReadings readFake() { return g_readings; }

DeviceReadings sampleReadings() {
  DeviceReadings r;
  r.heapTotal = 380000;
  r.heapFree = 230000;
  r.heapLargest = 110000;
  r.heapMin = 200000;
  r.stackFreeMin = 3300;
  r.flashRefused = 0;
  r.formatsRefused = 0;
  return r;
}

// The value of `key` in a status line, or "" if the line has no such key.
std::string field(const std::string& line, const std::string& key) {
  const std::string needle = " " + key + "=";
  const auto at = line.find(needle);
  if (at == std::string::npos) return "";
  const auto start = at + needle.size();
  const auto end = line.find_first_of(" \n", start);
  return line.substr(start, end - start);
}

}  // namespace

TEST_CASE("a duration window keeps count, average and maximum") {
  DurationWindow w;
  CHECK(w.count() == 0);
  CHECK(w.average() == 0);
  CHECK(w.max() == 0);
  w.add(10);
  w.add(13);
  w.add(40);
  CHECK(w.count() == 3);
  CHECK(w.average() == 21);  // 63 / 3
  CHECK(w.max() == 40);
  w.clear();
  CHECK(w.count() == 0);
  CHECK(w.max() == 0);
}

TEST_CASE("a duration window's sum doesn't overflow 32 bits") {
  DurationWindow w;
  w.add(std::numeric_limits<std::uint32_t>::max());
  w.add(std::numeric_limits<std::uint32_t>::max());
  CHECK(w.average() == std::numeric_limits<std::uint32_t>::max());
}

TEST_CASE("a status line has every field, in a fixed order") {
  StatusSample s;
  s.event = StatusEvent::Play;
  s.uptimeMs = 61000;
  s.readings = sampleReadings();
  s.stackSize = 16384;
  s.frames = 12;
  s.pushAvgUs = 13100;
  s.pushMaxUs = 13900;
  s.renderAvgUs = 2100;
  s.renderMaxUs = 9000;
  s.keyMaxUs = 800;
  s.keyUs = 0;
  s.dropped = 2;
  s.firmware = "0.1.0+gabc1234";
  s.bootId = 0xabcd;
  s.reset = "poweron";
  s.displayWidth = 240;
  s.displayHeight = 135;
  char buf[StatusReporter::kLineCapacity];
  const std::size_t n = formatStatusLine(s, buf, sizeof buf);
  CHECK(std::string(buf, n) ==
        "[tandem] status v=1 ev=play up_ms=61000 heap_total=380000 heap_free=230000 heap_largest=110000 "
        "heap_min=200000 stack_size=16384 stack_free_min=3300 frames=12 push_avg_us=13100 push_max_us=13900 "
        "render_avg_us=2100 render_max_us=9000 key_max_us=800 key_us=0 dropped=2 flash_refused=0 "
        "formats_refused=0 fw=0.1.0+gabc1234 boot=0000abcd reset=poweron disp_w=240 disp_h=135\n");
}

TEST_CASE("every event has its name") {
  StatusSample s;
  char buf[StatusReporter::kLineCapacity];
  const std::pair<StatusEvent, const char*> names[] = {{StatusEvent::Boot, "boot"},
                                                       {StatusEvent::Start, "start"},
                                                       {StatusEvent::Slow, "slow"},
                                                       {StatusEvent::Play, "play"},
                                                       {StatusEvent::Ask, "ask"}};
  for (const auto& [event, name] : names) {
    s.event = event;
    const std::size_t n = formatStatusLine(s, buf, sizeof buf);
    CHECK(field(std::string(buf, n), "ev") == name);
  }
}

TEST_CASE("the longest possible line fits the reporter's buffer") {
  constexpr std::uint32_t big = std::numeric_limits<std::uint32_t>::max();
  StatusSample s;
  s.event = StatusEvent::Start;
  s.uptimeMs = big;
  s.readings = {big, big, big, big, big, big, big};
  s.stackSize = big;
  s.frames = s.pushAvgUs = s.pushMaxUs = s.renderAvgUs = s.renderMaxUs = big;
  s.keyMaxUs = s.keyUs = s.dropped = big;
  s.firmware = "99999.99999.99999+g0123456.dirty";  // longer than any real version
  s.bootId = big;
  s.reset = "a_long_reset_name";  // longer than any name the firmware gives
  s.displayWidth = s.displayHeight = std::numeric_limits<std::uint16_t>::max();
  char buf[StatusReporter::kLineCapacity];
  const std::size_t n = formatStatusLine(s, buf, sizeof buf);
  REQUIRE(n > 0);
  CHECK(n < sizeof buf);
  CHECK(buf[n - 1] == '\n');
}

TEST_CASE("a buffer too small for the line gives nothing") {
  StatusSample s;
  char buf[40];
  CHECK(formatStatusLine(s, buf, sizeof buf) == 0);
}

TEST_CASE("boot reports the readings once") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.boot(1500);
  REQUIRE(sink.lines.size() == 1);
  const std::string& line = sink.lines[0];
  CHECK(line.rfind("[tandem] status v=1 ev=boot ", 0) == 0);
  CHECK(field(line, "up_ms") == "1500");
  CHECK(field(line, "heap_total") == "380000");
  CHECK(field(line, "heap_free") == "230000");
  CHECK(field(line, "heap_largest") == "110000");
  CHECK(field(line, "heap_min") == "200000");
  CHECK(field(line, "stack_size") == "16384");
  CHECK(field(line, "stack_free_min") == "3300");
  CHECK(field(line, "frames") == "0");
  CHECK(field(line, "fw") == "0.1.0+gabc1234");
  CHECK(field(line, "boot") == "00000000");  // not set yet
  CHECK(field(line, "reset") == "unknown");
  CHECK(field(line, "disp_w") == "0");  // not set yet
  CHECK(field(line, "disp_h") == "0");
}

TEST_CASE("every line names this boot and why the chip reset") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.setBoot(0x1234abcd, "panic");
  r.boot(0);
  r.started(10);
  r.poll(10 + StatusReporter::kPeriodMs, true, true);
  REQUIRE(sink.lines.size() == 6);  // boot, start, replayed boot and start, ask, play
  for (const std::string& l : sink.lines) {
    CHECK(field(l, "boot") == "1234abcd");
    CHECK(field(l, "reset") == "panic");
  }
}

TEST_CASE("every line carries the display's size, replays included") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.setDisplay(240, 135);
  r.boot(0);
  r.started(10);
  r.poll(10 + StatusReporter::kPeriodMs, true, true);
  REQUIRE(sink.lines.size() == 6);  // boot, start, replayed boot and start, ask, play
  for (const std::string& l : sink.lines) {
    CHECK(field(l, "disp_w") == "240");
    CHECK(field(l, "disp_h") == "135");
  }
}

TEST_CASE("play lines summarise the frames of their window, then start a new one") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.boot(0);
  r.started(1000);
  r.frame(2000, 13000);
  r.frame(4000, 13200);
  r.frame(9000, 14000);
  r.key(2000, 300);
  r.key(3000, 900);
  r.poll(10999, true, false);
  CHECK(sink.lines.size() == 2);  // boot and start: the period runs from the start
  r.poll(11000, true, false);
  REQUIRE(sink.lines.size() == 3);
  const std::string& play = sink.lines[2];
  CHECK(field(play, "ev") == "play");
  CHECK(field(play, "up_ms") == "11000");
  CHECK(field(play, "frames") == "3");
  CHECK(field(play, "push_avg_us") == "13400");
  CHECK(field(play, "push_max_us") == "14000");
  CHECK(field(play, "render_avg_us") == "5000");
  CHECK(field(play, "render_max_us") == "9000");
  CHECK(field(play, "key_max_us") == "900");
  CHECK(field(play, "key_us") == "0");

  r.poll(21000, true, false);
  REQUIRE(sink.lines.size() == 4);
  CHECK(field(sink.lines[3], "frames") == "0");
  CHECK(field(sink.lines[3], "push_max_us") == "0");
  CHECK(field(sink.lines[3], "key_max_us") == "0");
}

TEST_CASE("no play lines while not playing") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.boot(0);
  r.poll(60000, false, false);
  CHECK(sink.lines.size() == 1);
}

TEST_CASE("a slow key is reported at once, with its own duration") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.boot(0);
  r.key(500, StatusReporter::kSlowKeyUs - 1);
  CHECK(sink.lines.size() == 1);
  r.key(550, StatusReporter::kSlowKeyUs);
  REQUIRE(sink.lines.size() == 2);
  CHECK(field(sink.lines[1], "key_us") == std::to_string(StatusReporter::kSlowKeyUs));
  g_readings.heapFree = 150000;
  r.key(600, 85000);
  REQUIRE(sink.lines.size() == 3);
  const std::string& slow = sink.lines[2];
  CHECK(field(slow, "ev") == "slow");
  CHECK(field(slow, "up_ms") == "600");
  CHECK(field(slow, "key_us") == "85000");
  CHECK(field(slow, "key_max_us") == "85000");
  CHECK(field(slow, "heap_free") == "150000");
}

TEST_CASE("asking replays boot and start, then reports now") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.boot(100);
  g_readings.heapFree = 180000;
  r.started(2000);
  g_readings.heapFree = 170000;
  r.poll(2500, true, true);
  REQUIRE(sink.lines.size() == 5);
  CHECK(field(sink.lines[2], "ev") == "boot");
  CHECK(field(sink.lines[2], "up_ms") == "100");
  CHECK(field(sink.lines[2], "heap_free") == "230000");
  CHECK(field(sink.lines[3], "ev") == "start");
  CHECK(field(sink.lines[3], "up_ms") == "2000");
  CHECK(field(sink.lines[3], "heap_free") == "180000");
  CHECK(field(sink.lines[4], "ev") == "ask");
  CHECK(field(sink.lines[4], "up_ms") == "2500");
  CHECK(field(sink.lines[4], "heap_free") == "170000");
}

TEST_CASE("asking before the game started replays only boot") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.boot(100);
  r.poll(300, false, true);
  REQUIRE(sink.lines.size() == 3);
  CHECK(field(sink.lines[1], "ev") == "boot");
  CHECK(field(sink.lines[2], "ev") == "ask");
}

TEST_CASE("a line is written only when the port has room for all of it, and drops are counted") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  sink.free = 50;
  r.boot(0);
  CHECK(sink.lines.empty());
  CHECK(r.dropped() == 1);
  sink.free = 1 << 20;
  r.started(10);
  REQUIRE(sink.lines.size() == 1);
  CHECK(field(sink.lines[0], "dropped") == "1");
  CHECK_FALSE(sink.overrun);
}

TEST_CASE("the reporting period survives the millisecond counter wrapping") {
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.boot(0);
  r.started(0xFFFFF000u);
  r.poll(0xFFFFF000u + StatusReporter::kPeriodMs - 1, true, false);
  CHECK(sink.lines.size() == 2);
  r.poll(0xFFFFF000u + StatusReporter::kPeriodMs, true, false);
  CHECK(sink.lines.size() == 3);
}

TEST_CASE("a start stamped after the loop read the time gives no early line") {
  // startGame() runs inside the key poll and can read millis() after loop()
  // did; the unsigned difference would wrap to a huge "elapsed" time.
  g_readings = sampleReadings();
  FakeSink sink;
  StatusReporter r(sink, readFake, 16384, "0.1.0+gabc1234");
  r.boot(0);
  r.started(1005);
  r.poll(1000, true, false);
  CHECK(sink.lines.size() == 2);
}

TEST_CASE("a line needs room for all of its bytes, not one fewer") {
  g_readings = sampleReadings();
  FakeSink probe;
  StatusReporter measure(probe, readFake, 16384, "0.1.0+gabc1234");
  measure.boot(0);
  REQUIRE(probe.lines.size() == 1);
  const std::size_t length = probe.lines[0].size();

  FakeSink tight;
  tight.free = length - 1;
  StatusReporter r1(tight, readFake, 16384, "0.1.0+gabc1234");
  r1.boot(0);
  CHECK(tight.lines.empty());
  CHECK(r1.dropped() == 1);

  FakeSink exact;
  exact.free = length;
  StatusReporter r2(exact, readFake, 16384, "0.1.0+gabc1234");
  r2.boot(0);
  CHECK(exact.lines.size() == 1);
  CHECK(r2.dropped() == 0);
}

TEST_CASE("a line too long for the buffer is dropped and counted, never cut") {
  g_readings = sampleReadings();
  FakeSink sink;
  const std::string longVersion(StatusReporter::kLineCapacity, 'x');
  StatusReporter r(sink, readFake, 16384, longVersion.c_str());
  r.boot(0);
  CHECK(sink.lines.empty());
  CHECK(r.dropped() == 1);
}

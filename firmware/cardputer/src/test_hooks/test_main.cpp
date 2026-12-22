// The test build's device glue: env:cardputer-test only (TANDEM_FW_TEST_HOOKS).
// Protocol, boundaries and measurements: docs/research/test-build.md.
//
// main.cpp is compiled unchanged inside this file (the test env leaves the
// file itself out of its build), so the hooks reach the adapter's own state
// (app, handle(), readDevice(), resetName()) while no line of the release
// source changes: the release images stay byte-identical. Every release env
// leaves this folder out (platformio.ini), and post_build.py rejects a
// release image that contains any of it.
//
// The seams, each either in this translation unit or a link-time wrap
// (-Wl,--wrap in the test env, as flash_guard does for the flash writers):
// - `Serial` inside main.cpp is SerialInput below. All of the host's bytes
//   go to the session; main.cpp's serialAsked() sees only the bytes that
//   weren't test commands, so any other byte still asks for a status report.
// - `esp_random` inside main.cpp records the boot id it draws, for `hello`.
// - loop(): the Arduino loop task's call goes to the wrapper below, which
//   delivers a queued engine KeyEvent through main.cpp's handle(), runs the
//   real loop(), then gives the session its turn and restarts if asked.
// - drainKeyEvents(): keyboard.cpp's poll gets the controller's real events
//   plus at most one injected KEY_EVENT byte, so decoding, M5Cardputer's
//   table, the Fn layer and the translator all run as for a real key.
// - showMessage() and presentFrame() are recorded, so `screen` can read the
//   adapter's own text screens and `frame` knows what the panel shows.

#if !defined(TANDEM_FW_TEST_HOOKS)
#error "test_hooks/ belongs to env:cardputer-test only (TANDEM_FW_TEST_HOOKS); never to a release build"
#endif

// main.cpp's own includes, first, so that the two macros below change only
// main.cpp's code and never a header.
#include <M5Cardputer.h>
#include <SD.h>
#include <SPI.h>
#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_system.h>
#include <sys/stat.h>

#include <algorithm>
#include <climits>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>

namespace tandem::cardputer::testhooks {

// What main.cpp calls on `Serial`. A call it makes that isn't here fails the
// test build's compile, never silently bypasses the filter.
class SerialInput {
 public:
  int available();
  int read();
  int availableForWrite() { return HWCDCSerial.availableForWrite(); }
  std::size_t write(const std::uint8_t* data, std::size_t size) { return HWCDCSerial.write(data, size); }
  std::size_t println(const char* text) { return HWCDCSerial.println(text); }
  std::size_t printf(const char* format, ...) __attribute__((format(printf, 2, 3)));
  std::size_t setTxBufferSize(std::size_t size) { return HWCDCSerial.setTxBufferSize(size); }
  void setTxTimeoutMs(std::uint32_t ms) { HWCDCSerial.setTxTimeoutMs(ms); }
};

extern SerialInput serialInput;

// The boot id main.cpp draws for its status lines.
std::uint32_t bootRandom();

}  // namespace tandem::cardputer::testhooks

#undef Serial
#define Serial ::tandem::cardputer::testhooks::serialInput
#define esp_random ::tandem::cardputer::testhooks::bootRandom
#include "../main.cpp"
#undef esp_random
#undef Serial
#define Serial HWCDCSerial

#include "test_protocol.hpp"

// The linker script's start of the heap (ESP-IDF's memory layout).
extern "C" char _heap_start;

namespace tandem::cardputer::testhooks {

namespace {

std::uint32_t gBootId = 0;
bool gHaveBootId = false;

// The adapter's last text screen as drawn: title, lines, version.
char gAdapterText[512];
std::size_t gAdapterLen = 0;
bool gAdapterOnPanel = false;
std::uint32_t gPresents = 0;

void appendAdapter(const char* text) {
  const std::size_t room = sizeof gAdapterText - gAdapterLen;
  const std::size_t n = std::min(std::strlen(text), room > 0 ? room - 1 : 0);
  std::memcpy(gAdapterText + gAdapterLen, text, n);
  gAdapterLen += n;
  if (gAdapterLen < sizeof gAdapterText) gAdapterText[gAdapterLen++] = '\n';
}

// keyboard.cpp's codesAt: M5Cardputer's own table.
KeyCodes deviceCodesAt(int x, int y) {
  Point2D_t p;
  p.x = x;
  p.y = y;
  const KeyValue_t v = M5Cardputer.Keyboard.getKeyValue(p);
  return KeyCodes{static_cast<std::uint8_t>(v.value_first), static_cast<std::uint8_t>(v.value_second),
                  static_cast<std::uint8_t>(v.value_third)};
}

bool playing() { return app.mode == Mode::Playing && app.game != nullptr; }

class DeviceTarget final : public Target {
 public:
  const char* firmware() override { return kFirmwareVersion; }
  std::uint32_t bootId() override { return gHaveBootId ? gBootId : 0; }
  const char* resetReason() override { return resetName(esp_reset_reason()); }
  const char* mode() override {
    switch (app.mode) {
      case Mode::Error: return "error";
      case Mode::Waiting: return "waiting";
      case Mode::Playing: return "playing";
      default: return "other";
    }
  }
  CodesAt keyMap() override { return deviceCodesAt; }
  ScreenSource screen(char* out, std::size_t cap, std::size_t& len) override {
    if (playing()) {
      const std::string text = app.game->screenText();  // allocates, on this command only
      len = std::min(text.size(), cap);
      std::memcpy(out, text.data(), len);
      return ScreenSource::Game;
    }
    if (gAdapterLen == 0) {
      len = 0;
      return ScreenSource::None;
    }
    len = std::min(gAdapterLen - 1, cap);  // without the last '\n'
    std::memcpy(out, gAdapterText, len);
    return ScreenSource::Adapter;
  }
  bool snapshot(GameSnapshot& out) override {
    if (!playing()) return false;
    out = app.game->snapshot();
    return true;
  }
  FrameInfo frame() override {
    FrameInfo f;
    if (app.frame) {
      f.pixels = app.frame->data();
      f.width = app.frame->width();
      f.height = app.frame->height();
      f.count = static_cast<std::size_t>(f.width * f.height);
    }
    // As setup() gives them to the status lines (disp_w, disp_h): a rotation
    // or panel regression shows here too.
    f.displayWidth = M5.Display.width();
    f.displayHeight = M5.Display.height();
    f.pending = playing() && app.game->needsRender();
    f.presents = gPresents;
    f.adapterOnPanel = gAdapterOnPanel;
    return f;
  }
  Memory memory() override {
    Memory m;
    m.readings = readDevice();
    m.uptimeMs = millis();
    m.stackSize = kLoopStackBytes;
    m.heapStart = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&_heap_start));
    return m;
  }
  std::size_t takeCues(Cue* out, std::size_t capacity) override {
    return playing() ? app.game->takeCues(out, capacity) : 0;
  }
};

DeviceTarget gTarget;
Session gSession(gTarget, serialSink);

}  // namespace

SerialInput serialInput;

int SerialInput::available() {
  const std::uint32_t now = millis();
  while (HWCDCSerial.available() > 0) {
    const int byte = HWCDCSerial.read();
    if (byte < 0) break;
    gSession.feed(static_cast<std::uint8_t>(byte), now);
  }
  const std::uint32_t asks = gSession.asks();
  return asks > static_cast<std::uint32_t>(INT_MAX) ? INT_MAX : static_cast<int>(asks);
}

int SerialInput::read() { return gSession.takeAsk() ? '\n' : -1; }

std::size_t SerialInput::printf(const char* format, ...) {
  va_list args;
  va_start(args, format);
  const std::size_t n = HWCDCSerial.vprintf(format, args);
  va_end(args);
  return n;
}

std::uint32_t bootRandom() {
  const std::uint32_t value = ::esp_random();
  if (!gHaveBootId) {
    gBootId = value;
    gHaveBootId = true;
  }
  return value;
}

// ---- link-time wraps (platformio.ini, env:cardputer-test) -----------------------
// Each name is the wrapped function's mangled one with __wrap_ or __real_
// in front. A seam that stops matching (a rename, a new signature, a flag
// dropped from platformio.ini) leaves its wrapper unreferenced, and
// --gc-sections then discards it, __real_ reference and all, so the link
// still succeeds: post_build.py's test-build audit is what fails such an
// image (image_check.TEST_BUILD_REQUIRED, docs/research/test-build.md).

void wrappedLoop() asm("__wrap__Z4loopv");
void wrappedLoop() {
  KeyEvent event;
  if (gSession.nextEvent(event)) {
    handle(event);  // main.cpp's dispatch, as the keyboard poll would call it
  }
  ::loop();  // defined in this file, so not itself wrapped
  const std::uint32_t now = millis();
  gSession.afterPass(now);
  if (gSession.restartDue(now)) {
    esp_restart();
  }
}

Drained realDrainKeyEvents(Tca8418Bus& bus) asm("__real__ZN6tandem9cardputer14drainKeyEventsERNS0_10Tca8418BusE");
Drained wrappedDrainKeyEvents(Tca8418Bus& bus) asm("__wrap__ZN6tandem9cardputer14drainKeyEventsERNS0_10Tca8418BusE");
Drained wrappedDrainKeyEvents(Tca8418Bus& bus) {
  Drained d = realDrainKeyEvents(bus);
  std::uint8_t raw = 0;
  // After the controller's own events, if the FIFO's worth of slots has
  // room; otherwise the injected event waits for the next poll.
  if (d.count < tca8418::kFifoDepth && gSession.nextRaw(raw)) {
    if (const auto t = decodeKeyEvent(raw)) {
      d.events[d.count++] = *t;
    }
  }
  return d;
}

void realShowMessage(const char* title, std::initializer_list<const char*> lines) asm(
    "__real__ZN6tandem9cardputer11showMessageEPKcSt16initializer_listIS2_E");
void wrappedShowMessage(const char* title, std::initializer_list<const char*> lines) asm(
    "__wrap__ZN6tandem9cardputer11showMessageEPKcSt16initializer_listIS2_E");
void wrappedShowMessage(const char* title, std::initializer_list<const char*> lines) {
  gAdapterLen = 0;
  appendAdapter(title);
  for (const char* line : lines) appendAdapter(line);
  appendAdapter(kFirmwareVersion);  // screen.cpp's last line
  gAdapterOnPanel = true;
  realShowMessage(title, lines);
}

void realPresentFrame(const Framebuffer& frame) asm("__real__ZN6tandem9cardputer12presentFrameERKNS_11FramebufferE");
void wrappedPresentFrame(const Framebuffer& frame) asm("__wrap__ZN6tandem9cardputer12presentFrameERKNS_11FramebufferE");
void wrappedPresentFrame(const Framebuffer& frame) {
  realPresentFrame(frame);
  ++gPresents;
  gAdapterOnPanel = false;
}

}  // namespace tandem::cardputer::testhooks

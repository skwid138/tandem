// Cardputer ADV backend for tandem-adventure: presents the engine's frame,
// turns key presses into KeyEvents, gives the engine SD-card storage and runs
// the tick loop. Hardware access stays here; the logic worth testing lives in
// key_translator, tca8418, sd_paths, sd_storage, loop_timing and
// status_report, which the host tests cover. Status lines on the USB serial
// port report heap, stack and frame timing (README.md, "Status lines").
//
// SD layout: /sd/tandem/adventures/<dir>/...         content, read only
//            /sd/tandem/saves/<id>/slot0/<role>.sav   saves, written by the
//            /sd/tandem/saves/<id>/slot1/<role>.sav   engine (ADR-0004)
// <id> is the adventure's `id` from adventure.toml. Nothing outside
// /sd/tandem is read or written.

#include <M5Cardputer.h>
#include <SD.h>
#include <SPI.h>
#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_system.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdint>
#include <memory>

#include "flash_guard.hpp"
#include "keyboard.hpp"
#include "loop_timing.hpp"
#include "screen.hpp"
#include "sd_paths.hpp"
#include "sd_storage.hpp"
#include "status_report.hpp"
#include "tandem/game.hpp"
#include "version.hpp"
#if defined(TANDEM_DIAG)
#include "diag.hpp"
#include "tandem/walkthrough.hpp"
#endif


// The game runs in Arduino's loop task, whose stack is 8,192 bytes by default
// (CONFIG_ARDUINO_LOOP_STACK_SIZE). Loading content recurses once per TOML
// nesting level, capped at 6 (engine/src/toml_config.hpp); the static
// worst case is in docs/research/embedded-platform.md ("Stack"). FatFs keeps
// its long-name buffer on the caller's stack too. The diagnostics build
// reports the measured high-water mark [HW], and so do the status lines.
constexpr std::size_t kLoopStackBytes = 16 * 1024;
SET_LOOP_TASK_STACK_SIZE(kLoopStackBytes);

namespace {

using namespace tandem::cardputer;

// microSD on the ADV: SPI2 (Arduino's SPI/FSPI) on G40/G39/G14, CS G12. The
// display has its own SPI3 bus and pins, so the two never share a bus.
constexpr int kSdSck = 40;
constexpr int kSdMiso = 39;
constexpr int kSdMosi = 14;
constexpr int kSdCs = 12;
// The Cap LoRa-1262's SX1262 sits on the same three SD lines with NSS on G5.
// Held high, it ignores the bus and keeps MISO released. The game never
// touches the radio's other pins (G3 reset, G4 DIO1, G6 BUSY) or the Cap's
// I2C expander at 0x43 (which powers the RF switch).
constexpr int kLoraNss = 5;
// 10 MHz rather than M5Stack's example 25 MHz: the Cap adds load to the shared
// lines and content files are small, so speed buys little [HW: confirm].
constexpr std::uint32_t kSdHz = 10'000'000;
// Files open at once. The VFS allocates a FatFs file object per slot when it
// mounts, each with a 4 KB buffer (FF_MAX_SS is 4096 in these libraries
// because of the wear-levelling sector size). The game never has more than
// one file open; two leaves a margin and saves about 12 KB against
// Arduino's default of 5 (ESP-IDF v5.5.5 vfs_fat.c, ffconf.h).
constexpr std::uint8_t kSdMaxOpenFiles = 2;

// Storage roots below the mount point. SdStorage creates any missing
// directory from just below "/sd" down, so a card needs only the content.
constexpr const char* kMountPoint = "/sd";
constexpr const char* kContentRoot = "tandem/adventures";
constexpr const char* kSavesRoot = "tandem/saves";
constexpr const char* kDiagSavesRoot = "tandem/saves/_diag";  // no adventure id starts with '_'

// The compiled-content build (env:cardputer-d2): every role is read from its
// compiled package ("<stem>.tpk", staged by `tandem-headless compile`), one
// contiguous block per loaded role, and the device never parses a role's
// TOML. The default build reads the TOML as before; both keep the same
// saves, so a card can go back and forth between the two builds.
#if defined(TANDEM_COMPILED_ROLES)
constexpr bool kCompiledRoles = true;
#else
constexpr bool kCompiledRoles = false;
#endif

// Idle between loop passes. Each pass drains the keyboard controller's whole
// FIFO (10 events), so a key is lost only if more than 10 events arrive
// during one pass, which takes a long blocking step (a content load); then
// the overflow is normally detected and every key counts as released
// (docs/keyboard.md, Overflow, lists the cases that can slip through).
constexpr std::uint32_t kLoopDelayMs = 5;
// At most about 30 pushes per second. The typewriter can ask for a redraw on
// nearly every tick, and each full push takes about 13 ms of SPI time.
constexpr std::uint32_t kMinFrameIntervalMs = 33;
// USB serial transmit buffer (Arduino's default is 256 B). Room for a few
// status lines at once (each up to about 430 B), so asking for a report gets
// all of it; costs 1.75 KB more heap than the default.
constexpr std::size_t kSerialTxBytes = 2048;

// Error: the adapter's "No SD card" screen; Enter retries, like the engine's
//   own error screen (docs/keyboard.md).
// Waiting: a notice (after a crash reset, or before diagnostics write to
//   the card); any key goes on to startGame(), like the engine's notices.
enum class Mode { Error, Waiting, Playing, Diag };

struct App {
  Mode mode = Mode::Error;
  std::unique_ptr<tandem::Framebuffer> frame;
  std::unique_ptr<SdStorage> content;
  std::unique_ptr<SdStorage> saves;
  std::unique_ptr<tandem::Game> game;
  Keyboard keyboard;
  std::uint32_t lastTickMs = 0;
  std::uint32_t lastPresentMs = 0;
  bool presentedOnce = false;
#if defined(TANDEM_DIAG)
  std::string diagReport;
  unsigned keyCount = 0;
  std::string typed;  // the last few characters, for the "reset" command
#endif
};

App app;

// The USB serial port (HWCDC, the USB-Serial/JTAG peripheral) for status
// lines. room() is the free space in its transmit buffer: a write that fits
// never waits, whether or not a host is reading.
class SerialSink final : public LineSink {
 public:
  std::size_t room() override {
    const int n = Serial.availableForWrite();
    return n > 0 ? static_cast<std::size_t>(n) : 0;
  }
  void write(const char* data, std::size_t size) override {
    Serial.write(reinterpret_cast<const std::uint8_t*>(data), size);
  }
};

// Called from the loop task only (setup() runs there too), so the stack
// high-water mark is the game's own.
DeviceReadings readDevice() {
  // Internal RAM that byte-wide code can use: the application's heap. This
  // chip has no PSRAM; the flag keeps it that way if a build ever had some.
  constexpr std::uint32_t kCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  DeviceReadings r;
  r.heapTotal = heap_caps_get_total_size(kCaps);
  r.heapFree = heap_caps_get_free_size(kCaps);
  r.heapLargest = heap_caps_get_largest_free_block(kCaps);
  r.heapMin = heap_caps_get_minimum_free_size(kCaps);
  // ESP-IDF's StackType_t is one byte, so this is in bytes.
  r.stackFreeMin = uxTaskGetStackHighWaterMark(nullptr);
  r.flashRefused = refusedFlashWrites();
  r.formatsRefused = refusedFormats();
  return r;
}

SerialSink serialSink;
StatusReporter statusReport(serialSink, readDevice, kLoopStackBytes, kFirmwareVersion);

// Any byte from the host asks for a status report (README.md, "Status lines").
bool serialAsked() {
  bool asked = false;
  while (Serial.available() > 0) {
    Serial.read();
    asked = true;
  }
  return asked;
}


// The microSD card, through Arduino's SD library (one FatFs volume at /sd).
// Every SdStorage holds this one object, so the content's and the saves'
// refresh() remount the same card (tandem::Storage::refresh).
class ArduinoSdCard final : public SdCard {
 public:
  bool mounted() const override { return mounted_; }

  // A card pulled and put back leaves a stale mount, and SD.begin() returns
  // at once while one exists (SD.cpp), so the old mount is ended first.
  // SD.end() does nothing when no card is mounted. Mounting reads the boot
  // sector and writes nothing.
  bool remount() override {
    SD.end();
    mounted_ = false;
    // The radio stays deselected before the shared lines are clocked again
    // (setup() set it; nothing else drives G5).
    digitalWrite(kLoraNss, HIGH);
    // No format on failure: a card that won't mount is reported, never wiped
    // (and f_mkfs is wrapped to refuse anyway, flash_guard.cpp).
    mounted_ = SD.begin(kSdCs, SPI, kSdHz, kMountPoint, kSdMaxOpenFiles, false);
    return mounted_;
  }

 private:
  bool mounted_ = false;
};

ArduinoSdCard sdCard;

#if defined(TANDEM_DIAG)
void showDiag(const std::string& last) {
  std::string text = app.diagReport;
  text += "keys " + std::to_string(app.keyCount) + ", last: " + last + "\n";
  text += "kbd overflows " + std::to_string(app.keyboard.overflows()) + ", resets " +
          std::to_string(app.keyboard.recoveries()) + "\n";
  text += "loop stack min free " + std::to_string(uxTaskGetStackHighWaterMark(nullptr)) + " B\n";
  text += "heap " + std::to_string(heap_caps_get_free_size(MALLOC_CAP_8BIT)) + " min " +
          std::to_string(heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT)) + "\n";
  showText("Diagnostics: press keys", text.c_str());
}

std::string heapLine(const char* what, std::size_t before, std::size_t after, std::size_t minBefore,
                     std::uint32_t ms) {
  const std::size_t minNow = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  // The low-water mark is since boot: it shows this step's peak only if it
  // went lower than anything before.
  const std::string peak = minNow < minBefore ? std::to_string(before - minNow) : "<=" + std::to_string(before - minBefore);
  return std::string(what) + " " + std::to_string(ms) + "ms kept " + std::to_string(before - after) + " peak " +
         peak + "\n";
}

bool isFile(const std::string& path) {
  struct stat st {};
  return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// The adventure whose load the diagnostics measure: TANDEM_ADVENTURE_DIR if
// the build defines it (-D TANDEM_ADVENTURE_DIR=\"name\"), otherwise the
// first one the library would list (by name, hidden names skipped).
std::string diagAdventureDir() {
#if defined(TANDEM_ADVENTURE_DIR)
  return TANDEM_ADVENTURE_DIR;
#else
  tandem::ListResult listed = app.content->listDirectories("", 16);
  if (!listed.ok()) {
    return {};
  }
  std::sort(listed.names.begin(), listed.names.end());
  for (const std::string& name : listed.names) {
    if (!name.empty() && name[0] != '.') {
      return name;
    }
  }
  return {};
#endif
}

// Scans the library, then loads one adventure and its first role with the
// real engine, as the game would, and reports time, heap and stack. Saves
// are read from a separate root, so the player's slots are never touched.
void measureContentLoad() {
  SdStorage diagSaves(sdCard, kMountPoint, kDiagSavesRoot);
  std::size_t before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  std::size_t minBefore = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  std::uint32_t t0 = millis();
  {
    tandem::Game::Options library;
    library.library = true;
    library.compiledRoles = kCompiledRoles;
    tandem::Game game(*app.content, diagSaves, library);  // the scan: every adventure.toml
    const std::uint32_t ms = millis() - t0;
    app.diagReport += heapLine("library", before, heap_caps_get_free_size(MALLOC_CAP_8BIT), minBefore, ms);
    const tandem::GameSnapshot snap = game.snapshot();
    app.diagReport += "screen " + snap.screen + (snap.error.empty() ? "" : ": " + snap.error.substr(0, 24)) + "\n";
  }
  const std::string dir = diagAdventureDir();
  const std::string adventureFile = std::string(kMountPoint) + "/" + kContentRoot + "/" + dir + "/adventure.toml";
  if (dir.empty() || !isFile(adventureFile)) {
    app.diagReport += "no adventure: load not measured\n";
    return;
  }
  std::vector<std::string> roles;
  std::string error;
  before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  minBefore = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  t0 = millis();
  const bool listed = tandem::adventureRoleIds(*app.content, dir, roles, error);
  app.diagReport += heapLine("roles", before, heap_caps_get_free_size(MALLOC_CAP_8BIT), minBefore, millis() - t0);
  if (!listed || roles.empty()) {
    app.diagReport += "roles failed: " + error.substr(0, 26) + "\n";
    return;
  }
  tandem::Game::Options options;
  options.adventureDir = dir;
  options.roleId = roles.front();
  options.compiledRoles = kCompiledRoles;  // the load measured is the build's own
  before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  minBefore = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  t0 = millis();
  {
    tandem::Game game(*app.content, diagSaves, options);
    const std::uint32_t ms = millis() - t0;
    app.diagReport += heapLine(options.roleId.substr(0, 12).c_str(), before, heap_caps_get_free_size(MALLOC_CAP_8BIT),
                               minBefore, ms);
    const tandem::GameSnapshot snap = game.snapshot();
    app.diagReport += "screen " + snap.screen + (snap.error.empty() ? "" : ": " + snap.error.substr(0, 24)) + "\n";
  }
  app.diagReport += "after load stack min free " + std::to_string(uxTaskGetStackHighWaterMark(nullptr)) + "\n";
}

// A 1-pixel white border on the four screen edges over dark blue: checks the
// panel offsets, rotation and byte order by eye.
void drawTestPattern(tandem::Framebuffer& f) {
  f.fill(tandem::rgb565(16, 24, 40));
  const tandem::Rgb565 white = tandem::rgb565(255, 255, 255);
  for (int x = 0; x < tandem::kScreenWidth; ++x) {
    f.setPixel(x, 0, white);
    f.setPixel(x, tandem::kScreenHeight - 1, white);
  }
  for (int y = 0; y < tandem::kScreenHeight; ++y) {
    f.setPixel(0, y, white);
    f.setPixel(tandem::kScreenWidth - 1, y, white);
  }
}

// Diagnostics instead of the game: an SD self-test, a content-load
// measurement, frame timing, then a screen that shows every KeyEvent. The
// test pattern stays on screen until the first key.
void startDiag() {
  app.content = std::make_unique<SdStorage>(sdCard, kMountPoint, kContentRoot);
  SdStorage selfTest(sdCard, kMountPoint, kDiagSavesRoot);
  app.diagReport = runSdSelfTest(selfTest);
  measureContentLoad();
  drawTestPattern(*app.frame);
  std::uint32_t total = 0;
  std::uint32_t worst = 0;
  constexpr int kFrames = 10;
  for (int i = 0; i < kFrames; ++i) {
    const std::uint32_t t0 = micros();
    presentFrame(*app.frame);
    const std::uint32_t dt = micros() - t0;
    total += dt;
    if (dt > worst) worst = dt;
  }
  app.diagReport += "frame push avg " + std::to_string(total / kFrames) + " us, max " + std::to_string(worst) + " us\n";
  Serial.printf("[tandem] diag:\n%s", app.diagReport.c_str());
  statusReport.poll(millis(), false, true);  // the startup figures again, and now
  app.mode = Mode::Diag;
}
#endif

// Tries to get from "nothing" to "playing". A card that won't mount ends on
// the adapter's "No SD card" screen, which waits for Enter, so a missing card
// can never cause a reboot loop. Everything after that is the engine's: the
// game starts on its library screen (every adventure in
// /tandem/adventures), and its error screen covers an empty or missing
// folder and content that doesn't load; Enter there refreshes the storage
// (remounts the card) and tries again.
void startGame() {
  app.mode = Mode::Error;
  app.game.reset();

  // Every attempt remounts: a card pulled and put back since the last one
  // would otherwise still be read through the stale mount.
  if (!sdCard.remount()) {
    showMessage("No SD card", {"Insert a FAT32 microSD card with", "adventures in /tandem/adventures/.", "",
                               "Enter: try again."});
    Serial.println("[tandem] SD mount failed");
    return;
  }
#if defined(TANDEM_DIAG)
  startDiag();
  return;
#endif
  app.content = std::make_unique<SdStorage>(sdCard, kMountPoint, kContentRoot);
  app.saves = std::make_unique<SdStorage>(sdCard, kMountPoint, kSavesRoot);

  // Every adventure on the card, each with its own saves under its id
  // (Game::Options::library, Storage::listDirectories).
  tandem::Game::Options options;
  options.library = true;
  options.compiledRoles = kCompiledRoles;
  app.game = std::make_unique<tandem::Game>(*app.content, *app.saves, options);
  app.mode = Mode::Playing;
  app.lastTickMs = millis();
  statusReport.started(app.lastTickMs);
}

// A key for the game, timed: a role load or a save shows up as a slow key.
void playKey(const tandem::KeyEvent& event) {
  const std::uint32_t t0 = micros();
  app.game->handleKey(event);
  statusReport.key(millis(), micros() - t0);
}

void handle(const tandem::KeyEvent& event) {
  if (app.mode == Mode::Waiting) {
    startGame();  // any key goes on past the notice
    return;
  }
  if (app.mode == Mode::Error) {
    if (event.key == tandem::Key::Enter) {
      startGame();  // Enter tries again, as on the engine's error screen
    }
    return;
  }
#if defined(TANDEM_DIAG)
  if (app.mode == Mode::Diag) {
    ++app.keyCount;
    const std::string text = describeKey(event);
    Serial.printf("[tandem] key %u: %s\n", app.keyCount, text.c_str());
    // Typing "reset" and Enter restarts the chip in software (esp_restart),
    // for the validation plan's Launcher stage.
    if (event.key == tandem::Key::Character) {
      app.typed = (app.typed + event.ch).substr(app.typed.size() >= 7 ? 1 : 0);
    } else if (event.key == tandem::Key::Enter && app.typed.size() >= 5 &&
               app.typed.compare(app.typed.size() - 5, 5, "reset") == 0) {
      showMessage("Software reset", {"esp_restart() in a moment."});
      Serial.println("[tandem] software reset requested");
      delay(300);
      esp_restart();
    } else {
      app.typed.clear();
    }
    showDiag(text);
    return;
  }
#endif
  playKey(event);
}

// A crash or watchdog reset means the last run went wrong, maybe while
// loading content: wait for a key before loading it again, so a bad file
// can't turn into a reboot loop that the player can't interrupt.
const char* crashReason(esp_reset_reason_t why) {
  switch (why) {
    case ESP_RST_PANIC: return "a crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "a watchdog";
    case ESP_RST_BROWNOUT: return "low power (brownout)";
    default: return nullptr;
  }
}

// esp_reset_reason() as the status lines' `reset=` value. The summary
// (scripts/status_summary.py) treats panic, the watchdogs, brownout, a CPU
// lock-up, a power glitch and unknown as problems; power-on, USB, software
// and the rest as expected.
const char* resetName(esp_reset_reason_t why) {
  switch (why) {
    case ESP_RST_POWERON: return "poweron";
    case ESP_RST_EXT: return "ext";
    case ESP_RST_SW: return "sw";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_DEEPSLEEP: return "deepsleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse";
    case ESP_RST_PWR_GLITCH: return "pwr_glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
    default: return "unknown";
  }
}

// One pass of play: tick, and render and push the frame when it changed.
// Not inlined, so loop()'s own frame (on the worst stack path) stays small.
__attribute__((noinline)) void playStep() {
  // Read the time after the keys: a key can start the game, which sets
  // lastTickMs from a later millis() (review 2, C3).
  const std::uint32_t now = millis();
  app.game->tick(tickDelta(now, app.lastTickMs));
  app.lastTickMs = now;
  // render() only when the frame is pushed, so a skipped frame costs
  // nothing and the next push shows the latest state.
  if (app.game->needsRender() && (!app.presentedOnce || now - app.lastPresentMs >= kMinFrameIntervalMs)) {
    const std::uint32_t t0 = micros();
    app.game->render(*app.frame);
    const std::uint32_t t1 = micros();
    presentFrame(*app.frame);
    statusReport.frame(t1 - t0, micros() - t1);
    app.lastPresentMs = now;
    app.presentedOnce = true;
  }
}

}  // namespace

void setup() {
  auto cfg = M5.config();
  // Only what the game uses: display, keyboard, USB serial. No speaker, mic,
  // IMU, RTC or external units, so nothing else is probed or powered. The
  // board is fixed at build time (BOARD_ID in platformio.ini), which skips
  // M5GFX's pin-probing autodetection and its NVS write.
  cfg.serial_baudrate = 115200;
  cfg.internal_imu = false;
  cfg.internal_rtc = false;
  cfg.internal_spk = false;
  cfg.internal_mic = false;
  cfg.external_imu = false;
  cfg.external_rtc = false;
  cfg.external_display_value = 0;
  cfg.external_speaker_value = 0;
  // Before begin(), which keeps a buffer that already exists (HWCDC.cpp).
  Serial.setTxBufferSize(kSerialTxBytes);
  // Never wait for the host: with the default 100 ms, a write to a full
  // buffer while USB is connected and nothing reads retries 20 times, about
  // 2 s (HWCDC.cpp, write). With 0 the excess is dropped at once, for every
  // Serial write and ESP-IDF's own log output, which shares the port. The
  // status lines check for room first anyway (status_report.hpp).
  Serial.setTxTimeoutMs(0);
  // false: not M5Cardputer's keyboard reader (see keyboard.hpp).
  M5Cardputer.begin(cfg, false);
  // Landscape, 240 x 135. M5GFX 0.3.1 gives the ADV's panel a rotation offset
  // of 1 and adds the rotation asked for (Panel_LCD::setRotation: (r + offset)
  // & 3), so 0 is landscape here; the 1 that M5Cardputer's examples use gives
  // a portrait 135 pixels wide, which turns and clips the frame. 2 is the same
  // landscape upside down. Every status line reports the size the panel ended
  // up with (disp_w, disp_h), and status_summary.py checks it.
  M5.Display.setRotation(0);
  statusReport.setDisplay(static_cast<std::uint16_t>(M5.Display.width()),
                          static_cast<std::uint16_t>(M5.Display.height()));

  // Deselect the radio before anything clocks the shared SPI lines. The
  // level goes into the output latch first, so switching the pin to output
  // can't pulse it low.
  gpio_set_level(static_cast<gpio_num_t>(kLoraNss), 1);
  pinMode(kLoraNss, OUTPUT);
  digitalWrite(kLoraNss, HIGH);
  SPI.begin(kSdSck, kSdMiso, kSdMosi, -1);

  showMessage("tandem-adventure", {"Starting..."});
  Serial.printf("[tandem] tandem-adventure %s\n", kFirmwareVersion);
  // A fresh number each boot, so a log tells a restart from an ask's replay.
  // With the radio off the RNG is not guaranteed to be truly random (ESP-IDF
  // "Random Number Generation"), so the summary never relies on the id
  // alone: a replay must also be followed by its ask, and every crash-type
  // reset reason is a problem wherever it appears.
  statusReport.setBoot(esp_random(), resetName(esp_reset_reason()));

  if (!app.keyboard.begin()) {
    Serial.println("[tandem] keyboard controller did not answer; retrying while polling");
  }
  // 64,800 bytes, once. Checked first: if it can't be had, say so on screen
  // instead of aborting into a reboot loop.
  if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < sizeof(tandem::Rgb565) * tandem::kScreenWidth * tandem::kScreenHeight + 4096) {
    showMessage("Out of memory", {"No room for the screen buffer."});
    statusReport.boot(millis());
    for (;;) delay(1000);
  }
  app.frame = std::make_unique<tandem::Framebuffer>();
  statusReport.boot(millis());

  if (const char* why = crashReason(esp_reset_reason())) {
    Serial.printf("[tandem] last reset: %s; waiting for a key\n", why);
    const std::string line = std::string("after ") + why + ".";
    showMessage("The game restarted", {line.c_str(), "", "Press any key to continue.", "",
                                       "If this keeps happening: switch", "off, take out the SD card and",
                                       "check the adventure on a computer."});
    app.mode = Mode::Waiting;
    return;
  }
#if defined(TANDEM_DIAG)
  // Diagnostics write test files: never before someone asked for them.
  showMessage("Diagnostics", {"Writes test files to the SD card,", "in /tandem/saves/_diag/.", "",
                              "Press any key to start."});
  app.mode = Mode::Waiting;
  return;
#endif
  startGame();
}

void loop() {
  app.keyboard.poll(millis(), handle);
  if (app.mode == Mode::Playing) {
    playStep();
  }
  statusReport.poll(millis(), app.mode == Mode::Playing, serialAsked());
  delay(kLoopDelayMs);
}

// Cardputer ADV backend for tandem-adventure: presents the engine's frame,
// turns key presses into KeyEvents, gives the engine SD-card storage and runs
// the tick loop. Hardware access stays here; the logic worth testing lives in
// key_translator and sd_paths, which the host tests cover.
//
// SD layout: /sd/tandem/adventures/<adventure>/... (content, read only)
//            /sd/tandem/saves/...                  (saves, written by the engine)
// Nothing outside /sd/tandem is read or written.

#include <M5Cardputer.h>
#include <SD.h>
#include <SPI.h>
#include <esp_heap_caps.h>
#include <sys/stat.h>

#include <memory>
#include <vector>

#include "flash_guard.hpp"
#include "key_translator.hpp"
#include "screen.hpp"
#include "sd_paths.hpp"
#include "sd_storage.hpp"
#include "tandem/game.hpp"
#include "version.hpp"
#if defined(TANDEM_TOML_PROBE)
#include "toml_probe.hpp"
#endif
#if defined(TANDEM_DIAG)
#include "diag.hpp"
#endif

#ifndef TANDEM_ADVENTURE_DIR
#define TANDEM_ADVENTURE_DIR "example"
#endif

// The game runs in Arduino's loop task, whose stack is 8,192 bytes by default
// (CONFIG_ARDUINO_LOOP_STACK_SIZE). Loading content needs about 6.3 KB plus
// about 1 KB per TOML nesting level (xtensa GCC 14.2 -fstack-usage, engine
// review), and FatFs keeps its long-name buffer on the caller's stack. 16 KB
// leaves room; the diagnostics build reports the high-water mark [HW].
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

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

constexpr const char* kMountPoint = "/sd";
constexpr const char* kTandemRoot = "/sd/tandem";
constexpr const char* kContentRoot = "/sd/tandem/adventures";
constexpr const char* kAdventureDir = TANDEM_ADVENTURE_DIR;

constexpr int kKeyColumns = 14;
constexpr int kKeyRows = 4;
// Idle between loop passes. The keyboard controller queues up to 10 events,
// so a pass every few ms cannot lose a key.
constexpr std::uint32_t kLoopDelayMs = 5;
// At most about 30 pushes per second. The typewriter can ask for a redraw on
// nearly every tick, and each full push takes about 13 ms of SPI time.
constexpr std::uint32_t kMinFrameIntervalMs = 33;

enum class Mode { Error, Playing, Diag };

struct App {
  Mode mode = Mode::Error;
  bool sdMounted = false;
  std::unique_ptr<tandem::Framebuffer> frame;
  std::unique_ptr<SdStorage> content;
  std::unique_ptr<SdStorage> saves;
  std::unique_ptr<tandem::Game> game;
  KeyTranslator keys;
  std::vector<Point2D_t> held;  // keys down at the previous poll
  std::vector<Point2D_t> down;  // keys down now
  std::uint32_t lastTickMs = 0;
  std::uint32_t lastPresentMs = 0;
  bool presentedOnce = false;
#if defined(TANDEM_DIAG)
  std::string diagReport;
  unsigned keyCount = 0;
#endif
};

App app;

void logBootReport(const char* stage) {
  Serial.printf("[tandem] %s: version %s, heap free %u, largest %u, min %u, flash writes refused %u\n", stage,
                kFirmwareVersion, static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_8BIT)),
                static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)),
                static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT)),
                static_cast<unsigned>(refusedFlashWrites()));
}

bool isFile(const std::string& path) {
  struct stat st {};
  return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool mountSd() {
  if (app.sdMounted) {
    return true;
  }
  // No format on failure: a card that won't mount is reported, never wiped.
  app.sdMounted = SD.begin(kSdCs, SPI, kSdHz, kMountPoint, kSdMaxOpenFiles, false);
  return app.sdMounted;
}

#if defined(TANDEM_DIAG)
void showDiag(const std::string& last) {
  std::string text = app.diagReport;
  text += "keys " + std::to_string(app.keyCount) + ", last: " + last + "\n";
  text += "loop stack min free " + std::to_string(uxTaskGetStackHighWaterMark(nullptr)) + " B\n";
  text += "heap " + std::to_string(heap_caps_get_free_size(MALLOC_CAP_8BIT)) + " min " +
          std::to_string(heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT)) + "\n";
  showText("Diagnostics: press keys", text.c_str());
}

// Diagnostics instead of the game: an SD self-test, frame timing, then a
// screen that shows every KeyEvent. Needs an SD card, not an adventure.
void startDiag() {
  app.saves = std::make_unique<SdStorage>(kTandemRoot);
  app.content = std::make_unique<SdStorage>(kContentRoot);
  app.diagReport = runSdSelfTest(*app.saves);
  // Frame timing with the placeholder engine's test pattern, which stays on
  // screen until the first key: a 1-pixel white border on the four screen
  // edges over dark blue checks offsets, rotation and byte order.
  tandem::Game::Options options;
  options.adventureDir = kAdventureDir;
  tandem::Game pattern(*app.content, *app.saves, options);
  std::uint32_t total = 0;
  std::uint32_t worst = 0;
  constexpr int kFrames = 10;
  for (int i = 0; i < kFrames; ++i) {
    pattern.render(*app.frame);
    const std::uint32_t t0 = micros();
    presentFrame(*app.frame);
    const std::uint32_t dt = micros() - t0;
    total += dt;
    if (dt > worst) worst = dt;
  }
  app.diagReport += "frame push avg " + std::to_string(total / kFrames) + " us, max " + std::to_string(worst) + " us\n";
  Serial.printf("[tandem] diag:\n%s", app.diagReport.c_str());
  logBootReport("diag");
  app.mode = Mode::Diag;
}
#endif

// Tries to get from "nothing" to "playing". Every failure ends on an error
// screen that waits for a key, so a missing card or missing content can never
// cause a reboot loop.
void startGame() {
  app.mode = Mode::Error;
  app.game.reset();

  if (!mountSd()) {
    showMessage("No SD card", {"Insert a FAT32 microSD card with", "/tandem/adventures/" TANDEM_ADVENTURE_DIR "/", "on it.", "",
                               "Press any key to try again."});
    Serial.println("[tandem] SD mount failed");
    return;
  }
#if defined(TANDEM_DIAG)
  startDiag();
  return;
#endif
  const std::string adventureFile = std::string(kContentRoot) + "/" + kAdventureDir + "/adventure.toml";
  if (!isFile(adventureFile)) {
    // A pulled card also lands here: retrying remounts it.
    SD.end();
    app.sdMounted = false;
    showMessage("Adventure missing", {"Not found on the SD card:", "/tandem/adventures/" TANDEM_ADVENTURE_DIR "/",
                                      "adventure.toml", "", "Press any key to try again."});
    Serial.printf("[tandem] missing %s\n", adventureFile.c_str());
    return;
  }

  app.content = std::make_unique<SdStorage>(kContentRoot);
  app.saves = std::make_unique<SdStorage>(kTandemRoot);

#if defined(TANDEM_TOML_PROBE)
  {
    const auto report = runTomlProbe(*app.content, kAdventureDir);
    Serial.printf("[tandem] toml probe %s:\n%s", report.ok ? "ok" : "FAILED", report.summary.c_str());
    showText(report.ok ? "TOML probe ok (any key)" : "TOML probe FAILED (any key)", report.summary.c_str());
    // Wait for a key so the report can be read; the probe is a measurement.
    while (!M5Cardputer.Keyboard.isPressed()) {
      M5Cardputer.Keyboard.updateKeyList();
      delay(kLoopDelayMs);
    }
  }
#endif

  tandem::Game::Options options;
  options.adventureDir = kAdventureDir;
  app.game = std::make_unique<tandem::Game>(*app.content, *app.saves, options);
  app.mode = Mode::Playing;
  app.lastTickMs = millis();
  logBootReport("game started");
}

void handle(const tandem::KeyEvent& event) {
  if (app.mode == Mode::Error) {
    startGame();  // any key retries
    return;
  }
#if defined(TANDEM_DIAG)
  if (app.mode == Mode::Diag) {
    ++app.keyCount;
    const std::string text = describeKey(event);
    Serial.printf("[tandem] key %u: %s\n", app.keyCount, text.c_str());
    showDiag(text);
    return;
  }
#endif
  app.game->handleKey(event);
}

bool contains(const std::vector<Point2D_t>& list, const Point2D_t& p) {
  for (const auto& q : list) {
    if (q == p) return true;
  }
  return false;
}

bool onKeyboard(const Point2D_t& p) { return p.x >= 0 && p.x < kKeyColumns && p.y >= 0 && p.y < kKeyRows; }

KeyCodes codesAt(const Point2D_t& p) {
  const KeyValue_t v = M5Cardputer.Keyboard.getKeyValue(p);
  return KeyCodes{static_cast<std::uint8_t>(v.value_first), static_cast<std::uint8_t>(v.value_second),
                  static_cast<std::uint8_t>(v.value_third)};
}

std::uint8_t idOf(const Point2D_t& p) { return static_cast<std::uint8_t>(p.y * kKeyColumns + p.x); }

// The library reports which keys are down, not presses, so presses and
// releases come from comparing that list with the previous one.
void pollKeyboard(std::uint32_t now) {
  M5Cardputer.Keyboard.updateKeyList();
  // A copy: handling a key can call startGame(), and the probe build reads
  // the keyboard there, which would change the library's list under us.
  auto& down = app.down;
  down.assign(M5Cardputer.Keyboard.keyList().begin(), M5Cardputer.Keyboard.keyList().end());
  for (const auto& p : app.held) {
    if (!contains(down, p)) app.keys.release(idOf(p), codesAt(p));
  }
  for (const auto& p : down) {
    if (!onKeyboard(p) || contains(app.held, p)) continue;
    if (auto event = app.keys.press(idOf(p), codesAt(p), now)) handle(*event);
  }
  app.held.clear();
  for (const auto& p : down) {
    if (onKeyboard(p)) app.held.push_back(p);
  }
  if (auto event = app.keys.repeat(now)) handle(*event);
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
  M5Cardputer.begin(cfg, true);
  M5.Display.setRotation(1);  // landscape, 240 x 135

  // Deselect the radio before anything clocks the shared SPI lines.
  pinMode(kLoraNss, OUTPUT);
  digitalWrite(kLoraNss, HIGH);
  SPI.begin(kSdSck, kSdMiso, kSdMosi, -1);

  showMessage("tandem-adventure", {"Starting..."});
  Serial.printf("[tandem] tandem-adventure %s\n", kFirmwareVersion);

  app.held.reserve(16);
  app.down.reserve(16);
  // 64,800 bytes, once. Checked first: if it can't be had, say so on screen
  // instead of aborting into a reboot loop.
  if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < sizeof(tandem::Rgb565) * tandem::kScreenWidth * tandem::kScreenHeight + 4096) {
    showMessage("Out of memory", {"No room for the screen buffer."});
    logBootReport("out of memory");
    for (;;) delay(1000);
  }
  app.frame = std::make_unique<tandem::Framebuffer>();
  logBootReport("boot");
  startGame();
}

void loop() {
  const std::uint32_t now = millis();
  pollKeyboard(now);
  if (app.mode == Mode::Playing) {
    app.game->tick(now - app.lastTickMs);
    app.lastTickMs = now;
    // render() only when the frame is pushed, so a skipped frame costs
    // nothing and the next push shows the latest state.
    if (app.game->needsRender() && (!app.presentedOnce || now - app.lastPresentMs >= kMinFrameIntervalMs)) {
      app.game->render(*app.frame);
      presentFrame(*app.frame);
      app.lastPresentMs = now;
      app.presentedOnce = true;
    }
  }
  delay(kLoopDelayMs);
}

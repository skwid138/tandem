// Cardputer ADV backend for tandem-adventure: presents the engine's frame,
// turns key presses into KeyEvents, gives the engine SD-card storage and runs
// the tick loop. Hardware access stays here; the logic worth testing lives in
// key_translator, sd_paths and sd_storage, which the host tests cover.
//
// SD layout: /sd/tandem/adventures/<dir>/...         content, read only
//            /sd/tandem/saves/<id>/slot0/<role>.sav   saves, written by the
//            /sd/tandem/saves/<id>/slot1/<role>.sav   engine (ADR-0004)
// <id> is the adventure's `id` from adventure.toml. Nothing outside
// /sd/tandem is read or written.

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
#if defined(TANDEM_DIAG)
#include "diag.hpp"
#include "tandem/walkthrough.hpp"
#endif

#ifndef TANDEM_ADVENTURE_DIR
#define TANDEM_ADVENTURE_DIR "example"
#endif

// The game runs in Arduino's loop task, whose stack is 8,192 bytes by default
// (CONFIG_ARDUINO_LOOP_STACK_SIZE). Loading content recurses once per TOML
// nesting level, capped at 6 (engine/src/toml_config.hpp); the static
// worst case is in docs/research/embedded-platform.md ("Stack"). FatFs keeps
// its long-name buffer on the caller's stack too. The diagnostics build
// reports the measured high-water mark [HW].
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

// Storage roots below the mount point. SdStorage creates any missing
// directory from just below "/sd" down, so a card needs only the content.
constexpr const char* kMountPoint = "/sd";
constexpr const char* kContentRoot = "tandem/adventures";
constexpr const char* kSavesRoot = "tandem/saves";
constexpr const char* kDiagSavesRoot = "tandem/saves/_diag";  // no adventure id starts with '_'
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

std::string heapLine(const char* what, std::size_t before, std::size_t after, std::size_t minBefore,
                     std::uint32_t ms) {
  const std::size_t minNow = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  // The low-water mark is since boot: it shows this step's peak only if it
  // went lower than anything before.
  const std::string peak = minNow < minBefore ? std::to_string(before - minNow) : "<=" + std::to_string(before - minBefore);
  return std::string(what) + " " + std::to_string(ms) + "ms kept " + std::to_string(before - after) + " peak " +
         peak + "\n";
}

// Loads the adventure and its first role with the real engine, as the game
// would, and reports time, heap and stack. Saves are read from a separate
// root, so the player's slots are never touched.
void measureContentLoad() {
  const std::string adventureFile =
      std::string(kMountPoint) + "/" + kContentRoot + "/" + kAdventureDir + "/adventure.toml";
  if (!isFile(adventureFile)) {
    app.diagReport += "no adventure: load not measured\n";
    return;
  }
  SdStorage diagSaves(kMountPoint, kDiagSavesRoot);
  std::vector<std::string> roles;
  std::string error;
  std::size_t before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  std::size_t minBefore = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  std::uint32_t t0 = millis();
  const bool listed = tandem::adventureRoleIds(*app.content, kAdventureDir, roles, error);
  app.diagReport += heapLine("roles", before, heap_caps_get_free_size(MALLOC_CAP_8BIT), minBefore, millis() - t0);
  if (!listed || roles.empty()) {
    app.diagReport += "roles failed: " + error.substr(0, 26) + "\n";
    return;
  }
  tandem::Game::Options options;
  options.adventureDir = kAdventureDir;
  options.roleId = roles.front();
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
  app.content = std::make_unique<SdStorage>(kMountPoint, kContentRoot);
  SdStorage selfTest(kMountPoint, kDiagSavesRoot);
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
  const std::string adventureFile =
      std::string(kMountPoint) + "/" + kContentRoot + "/" + kAdventureDir + "/adventure.toml";
  if (!isFile(adventureFile)) {
    // A pulled card also lands here: retrying remounts it.
    SD.end();
    app.sdMounted = false;
    showMessage("Adventure missing", {"Not found on the SD card:", "/tandem/adventures/" TANDEM_ADVENTURE_DIR "/",
                                      "adventure.toml", "", "Press any key to try again."});
    Serial.printf("[tandem] missing %s\n", adventureFile.c_str());
    return;
  }

  app.content = std::make_unique<SdStorage>(kMountPoint, kContentRoot);
  app.saves = std::make_unique<SdStorage>(kMountPoint, kSavesRoot);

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
  // A copy: handling a key can call startGame(), which must not change the
  // list this loop walks.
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

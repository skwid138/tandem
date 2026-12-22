#pragma once

// The virtual Cardputer ADV behind the fakes: a deterministic clock, the GPIO
// lines the firmware touches, the USB serial port, a TCA8418 on the internal
// I2C bus, a microSD card that is a host directory, the reset reason and an
// allocation-accounting heap. The harness (harness/run.cpp) drives it and
// reads it; the firmware sees it only through the fake Arduino, ESP-IDF and
// M5 headers in ../fakes.
//
// A run of this board is NATIVE evidence about the firmware's own logic: it
// says nothing about the chip, the panel, the card or the keyboard matrix.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

namespace native {

// The keyboard controller, modelled on the register map in the TI TCA8418
// datasheet as the firmware's tca8418.hpp summarises it: a 10-deep event
// FIFO (KEY_EVENT_A pops), INT_STAT bits cleared by writing 1, keypad rows and
// columns enabled by KP_GPIO1-3, overflow losing new events (CFG.OVR_FLOW_M
// = 0, the reset value). Not validated against the silicon.
struct Tca8418Model {
  std::uint8_t cfg = 0;
  std::uint8_t intStat = 0;
  std::uint8_t kpGpio[3] = {0, 0, 0};
  std::deque<std::uint8_t> fifo;
  bool intStuck = false;  // fault: INT held low with nothing to report
  // The datasheet (TI SCPS215G, June 2018) reads two ways. Section 8.3.1.4:
  // a full FIFO sets OVR_FLOW_INT, and CFG's OVR_FLOW_M picks which event is
  // lost. Its overflow erratum (8.6.4.1): overflow is detected only when CFG
  // bits 3 (OVR_FLOW_IEN) and 5 (OVR_FLOW_M) are both set. The default model
  // is the first reading; overflowNeedsCfg selects the second.
  bool overflowNeedsCfg = false;

  std::uint32_t reads = 0;
  std::uint32_t writes = 0;
  std::uint32_t configureWrites = 0;  // writes to KP_GPIO1-3
  std::uint32_t eventsQueued = 0;
  std::uint32_t eventsLost = 0;            // FIFO full
  std::uint32_t eventsUnconfigured = 0;    // key outside the enabled keypad

  bool read(std::uint8_t reg, std::uint8_t& value);
  bool write(std::uint8_t reg, std::uint8_t value);
  // A key at the chip's matrix position went down or up.
  bool keyEvent(int row, int column, bool pressed);
  // INT is open drain, low while asserted.
  bool intAsserted() const;
};

struct GpioPin {
  bool configured = false;  // passed to pinMode() (Arduino's peripheral manager knows it)
  bool output = false;
  std::uint8_t latch = 0;  // output level, kept while an input; 0 after reset
};

// What is at the other end of the USB-Serial/JTAG port. HWCDC.cpp (Arduino-
// ESP32 3.3.12) treats the last two differently when its ring buffer is full:
//   Stalled (connected, nobody reading): a write that doesn't fit is refused
//     whole, after the TX timeout (0 here, as the firmware sets it).
//   Absent (not connected): flushTXBuffer() drops the OLDEST queued bytes to
//     make room, so the newest output survives and the oldest may be cut.
enum class Host { Reading, Stalled, Absent };

struct SerialPort {
  std::size_t txCapacity = 256;  // Arduino-ESP32's default until setTxBufferSize
  std::deque<char> ring;         // queued for the host; empty while it reads
  Host host = Host::Reading;
  std::deque<std::uint8_t> rx;
  std::string partial;
  std::vector<std::string> lines;
  std::uint32_t bytesRefused = 0;       // Stalled: writes refused whole
  std::uint32_t bytesDroppedOldest = 0; // Absent: queued bytes pushed out
};

struct SdCardModel {
  std::string hostRoot;          // the directory that is the card
  bool present = true;
  std::uint32_t cardGeneration = 0;   // bumped when the card is pulled
  bool mounted = false;
  std::uint32_t mountGeneration = 0;  // the card the mount belongs to
  std::string mountPoint = "/sd";
  std::uint32_t mounts = 0;
  std::uint32_t mountFailures = 0;
  std::uint32_t beginWhileMounted = 0;  // SD.begin() with a mount in place
  std::uint32_t formatRequests = 0;     // begin(..., formatIfEmpty = true)
  std::uint32_t opens = 0;
  std::uint32_t failedOps = 0;
  std::uint32_t escapes = 0;  // a path that would leave the card
  int powerCutOnSaveOpen = -1;  // fault: cut power at the n-th truncating open of a save (0-based)
  std::uint32_t saveReadErrorsLeft = 0;  // fault: the next n opens of a save for reading fail with EIO
  std::uint32_t saveOpens = 0;
  // Opens (attempts, failed ones included) of content files under
  // /tandem/adventures, by kind. They show which role reader ran: the
  // compiled-content build reads "<stem>.tpk" and never a role's TOML; the
  // TOML build reads "<stem>.toml". adventure.toml is read by both.
  std::uint32_t packageOpens = 0;    // *.tpk
  std::uint32_t roleTomlOpens = 0;   // *.toml other than adventure.toml
  std::uint32_t adventureOpens = 0;  // adventure.toml
  // Fault: the next n content reads (read() on a file opened under
  // /tandem/adventures) fail with EIO, as a flaky contact mid-load would.
  std::uint32_t contentReadErrorsLeft = 0;
  // Fault: the same for role files only (a role package, *.tpk, or a role's
  // TOML file: whichever the build reads), so a load fails past
  // adventure.toml.
  std::uint32_t roleReadErrorsLeft = 0;
  // Fault: the next n save writes (write() on a file opened under
  // /tandem/saves) fail with EIO.
  std::uint32_t saveWriteErrorsLeft = 0;
};

struct Safety {
  // The Cap LoRa-1262's NSS (G5) must be driven high before anything clocks
  // the shared SD lines, and never driven low by the game.
  std::uint32_t nssDrivenLow = 0;
  std::uint32_t spiBeginWithoutNss = 0;
  std::uint32_t sdBeginWithoutNss = 0;
};

// Counts only allocations made while the firmware runs (setup(), loop()),
// not the harness's or M5GFX's own (its SDL panel keeps a framebuffer the
// device's panel driver doesn't have).
struct HeapModel {
  bool accounting = false;
  std::size_t budget = 300 * 1024;  // a round figure near the device's estimate
  std::size_t live = 0;
  std::size_t peak = 0;
  std::uint64_t allocations = 0;
  std::uint64_t frees = 0;
};

struct BoardConfig {
  std::string sdRoot;
  bool cardPresent = true;
  int resetReason = 1;          // esp_reset_reason_t, ESP_RST_POWERON
  std::uint32_t bootId = 0x5eed0001;
  std::uint64_t startMs = 0;
  std::uint64_t maxVirtualMs = 24ull * 3600 * 1000;
  std::string serialLogPath;
  bool serialLogAppend = false;  // a later boot of the same device (bridge.cpp)
  // Appended to on every content open (native_vfs.cpp): "<boot id> <kind>
  // <card path>", kind pkg, toml or adv. Kept across boots and written at
  // once, so a boot that ends by SIGKILL leaves its evidence too.
  std::string contentLogPath;
  bool serialEcho = false;
  Host host = Host::Reading;
  std::uint8_t tcaCfg = 0;  // the keyboard controller's CFG at boot (power-on: 0)
  bool tcaOverflowNeedsCfg = false;
};

struct Board {
  BoardConfig config;
  std::uint64_t nowUs = 0;
  std::uint64_t deadlineUs = 0;
  GpioPin gpio[49];
  SerialPort serial;
  Tca8418Model tca;
  SdCardModel sd;
  Safety safety;
  HeapModel heap;
  std::uint32_t randomState = 0;
  bool keyboardLibraryStarted = false;
  std::FILE* serialLog = nullptr;
  int contentLogFd = -1;
  int i2cFailuresLeft = 0;  // fault: NACK the next n transfers
  // A host bridged to the port (bridge.cpp): every byte the firmware's port
  // delivers, as it is delivered. Null: the log only.
  void (*serialOut)(const char* data, std::size_t size) = nullptr;
  // What esp_restart() does instead of ending the process (exit 78): the
  // bridge boots the device again on the same card and the same connection.
  void (*onRestart)() = nullptr;
};

extern Board board;

// Turns heap accounting off while a fake does its own bookkeeping (the
// serial log's strings), so only the firmware's allocations count.
class Uncounted {
 public:
  Uncounted();
  ~Uncounted();
  Uncounted(const Uncounted&) = delete;
  Uncounted& operator=(const Uncounted&) = delete;

 private:
  bool was_;
};

void configure(const BoardConfig& config);
// Advances the virtual clock. Exits the process (code 4) once the virtual
// time limit is passed: a firmware stuck in a delay() loop ends there.
void advanceMs(std::uint32_t ms);
void serialInject(std::uint8_t byte);
// The host changes: when it starts reading, what was queued arrives now.
void setHost(Host host);
void setCardPresent(bool present);
// Ends the process like a power cut: logs flushed, nothing else (exit 77).
[[noreturn]] void powerCut(const char* why);
void closeLogs();

// Exit codes the harness and the fakes share.
constexpr int kExitHung = 4;
constexpr int kExitPowerCut = 77;
constexpr int kExitSoftwareReset = 78;

// The radio's chip select on the Cap LoRa-1262, and the keyboard's INT.
constexpr int kLoraNssPin = 5;
constexpr int kKeyboardIntPin = 11;

}  // namespace native

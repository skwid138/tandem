// The virtual board's state and the definitions behind the fake headers
// (../fakes). See virtual_board.hpp.

#include "virtual_board.hpp"

#include <Arduino.h>
#include <M5Cardputer.h>
#include <SD.h>
#include <SPI.h>
#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_system.h>

#include <fcntl.h>

#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <new>
#include <unistd.h>

namespace native {

Board board;

Uncounted::Uncounted() : was_(board.heap.accounting) { board.heap.accounting = false; }
Uncounted::~Uncounted() { board.heap.accounting = was_; }

namespace {

constexpr std::uint8_t kTcaAddress = 0x34;
constexpr std::size_t kFifoDepth = 10;

void logLine(const std::string& line) {
  board.serial.lines.push_back(line);
  // The capture format the hardware tools write and status_summary.py reads
  // ("HH:MM:SS.mmm > line"), stamped with virtual time.
  const std::uint64_t ms = board.nowUs / 1000;
  char stamp[32];
  std::snprintf(stamp, sizeof stamp, "%02u:%02u:%02u.%03u > ", static_cast<unsigned>((ms / 3600000) % 24),
                static_cast<unsigned>((ms / 60000) % 60), static_cast<unsigned>((ms / 1000) % 60),
                static_cast<unsigned>(ms % 1000));
  if (board.serialLog != nullptr) {
    std::fprintf(board.serialLog, "%s%s\n", stamp, line.c_str());
  }
  if (board.config.serialEcho) {
    std::fprintf(stderr, "%s%s\n", stamp, line.c_str());
  }
}

void serialBytes(const char* data, std::size_t size) {
  if (board.serialOut != nullptr) board.serialOut(data, size);
  for (std::size_t i = 0; i < size; ++i) {
    if (data[i] == '\n') {
      logLine(board.serial.partial);
      board.serial.partial.clear();
    } else if (data[i] != '\r') {
      board.serial.partial.push_back(data[i]);
    }
  }
}

bool nssDeselected() {
  const GpioPin& p = board.gpio[kLoraNssPin];
  return p.output && p.latch == HIGH;
}

}  // namespace

void configure(const BoardConfig& config) {
  board.config = config;
  board.nowUs = config.startMs * 1000;
  board.deadlineUs = board.nowUs + config.maxVirtualMs * 1000;
  board.sd.hostRoot = config.sdRoot;
  board.sd.present = config.cardPresent;
  board.serial.host = config.host;
  board.randomState = config.bootId;
  board.tca.cfg = config.tcaCfg;
  board.tca.overflowNeedsCfg = config.tcaOverflowNeedsCfg;
  if (!config.contentLogPath.empty()) {
    board.contentLogFd = ::open(config.contentLogPath.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
  }
  if (!config.serialLogPath.empty()) {
    board.serialLog = std::fopen(config.serialLogPath.c_str(), config.serialLogAppend ? "a" : "w");
    // Line-buffered: a serial monitor has every line the device sent, so the log must too
    // when the process is killed (a power cut by SIGKILL), not lose a buffer's worth of tail
    // and end in a cut line that a log reader then counts as a problem.
    if (board.serialLog != nullptr) {
      std::setvbuf(board.serialLog, nullptr, _IOLBF, 0);
    }
  }
}

void advanceMs(std::uint32_t ms) {
  board.nowUs += static_cast<std::uint64_t>(ms) * 1000;
  if (board.nowUs > board.deadlineUs) {
    std::fprintf(stderr, "native: virtual time limit reached in delay(); the firmware is stuck\n");
    closeLogs();
    std::_Exit(kExitHung);
  }
}

void serialInject(std::uint8_t byte) { board.serial.rx.push_back(byte); }

void setHost(Host host) {
  SerialPort& s = board.serial;
  s.host = host;
  if (host != Host::Reading || s.ring.empty()) return;
  const std::string queued(s.ring.begin(), s.ring.end());
  s.ring.clear();
  serialBytes(queued.data(), queued.size());
}

void setCardPresent(bool present) {
  if (board.sd.present && !present) {
    ++board.sd.cardGeneration;  // whatever was mounted is now stale
  }
  board.sd.present = present;
}

void closeLogs() {
  if (!board.serial.partial.empty()) {
    logLine(board.serial.partial);
    board.serial.partial.clear();
  }
  if (board.serialLog != nullptr) {
    std::fclose(board.serialLog);
    board.serialLog = nullptr;
  }
}

void powerCut(const char* why) {
  std::fprintf(stderr, "native: power cut (%s) at %llu ms\n", why,
               static_cast<unsigned long long>(board.nowUs / 1000));
  // With a host bridged to the port (bridge.cpp), stdout may be the port
  // itself, and a device loses power without a word: the report stays on
  // stderr.
  if (board.serialOut == nullptr) {
    std::printf("{\"version\": 1, \"powerCut\": true, \"why\": \"%s\", \"virtualMs\": %llu}\n", why,
                static_cast<unsigned long long>(board.nowUs / 1000));
    std::fflush(stdout);
  }
  closeLogs();
  std::_Exit(kExitPowerCut);
}

// --- TCA8418 ---------------------------------------------------------------

bool Tca8418Model::read(std::uint8_t reg, std::uint8_t& value) {
  ++reads;
  switch (reg) {
    case 0x01: value = cfg; break;
    case 0x02: value = intStat; break;
    case 0x03: value = static_cast<std::uint8_t>(fifo.size() & 0x0F); break;
    case 0x04:
      if (fifo.empty()) {
        value = 0;
      } else {
        value = fifo.front();
        fifo.pop_front();
      }
      break;
    case 0x1D:
    case 0x1E:
    case 0x1F: value = kpGpio[reg - 0x1D]; break;
    default: value = 0; break;
  }
  return true;
}

bool Tca8418Model::write(std::uint8_t reg, std::uint8_t value) {
  ++writes;
  switch (reg) {
    case 0x01: cfg = value; break;
    case 0x02: intStat = static_cast<std::uint8_t>(intStat & ~value); break;  // write 1 to clear
    case 0x1D:
    case 0x1E:
    case 0x1F:
      kpGpio[reg - 0x1D] = value;
      ++configureWrites;
      break;
    default: break;
  }
  return true;
}

bool Tca8418Model::keyEvent(int row, int column, bool pressed) {
  const bool rowOn = (kpGpio[0] >> row) & 1;
  const bool colOn = column < 8 ? ((kpGpio[1] >> column) & 1) : ((kpGpio[2] >> (column - 8)) & 1);
  if (!rowOn || !colOn) {
    ++eventsUnconfigured;
    return false;
  }
  const auto code = static_cast<std::uint8_t>(row * 10 + column + 1);
  const auto event = static_cast<std::uint8_t>(pressed ? (code | 0x80) : code);
  if (fifo.size() >= kFifoDepth) {
    const bool detected = !overflowNeedsCfg || (cfg & 0x28) == 0x28;
    if (detected) intStat |= 0x08;  // OVR_FLOW_INT
    ++eventsLost;
    if ((cfg & 0x20) == 0) return false;  // OVR_FLOW_M = 0: the new event is lost
    fifo.pop_front();                     // OVR_FLOW_M = 1: the oldest is pushed out
    fifo.push_back(event);
    return true;
  }
  fifo.push_back(event);
  intStat |= 0x01;  // K_INT
  ++eventsQueued;
  return true;
}

bool Tca8418Model::intAsserted() const {
  if (intStuck) return true;
  const bool keyInt = (cfg & 0x01) && (intStat & 0x01);       // KE_IEN
  const bool overflowInt = (cfg & 0x08) && (intStat & 0x08);  // OVR_FLOW_IEN
  return keyInt || overflowInt;
}

}  // namespace native

using native::board;

// --- Arduino ---------------------------------------------------------------

std::uint32_t millis() { return static_cast<std::uint32_t>(board.nowUs / 1000); }
std::uint32_t micros() { return static_cast<std::uint32_t>(board.nowUs); }
void delay(std::uint32_t ms) { native::advanceMs(ms); }

void pinMode(std::uint8_t pin, std::uint8_t mode) {
  if (pin >= 49) return;
  native::GpioPin& p = board.gpio[pin];
  p.configured = true;
  p.output = mode == OUTPUT;
  if (p.output && pin == native::kLoraNssPin && p.latch == LOW) {
    ++board.safety.nssDrivenLow;  // the pin starts driving its latch: low
  }
}

void digitalWrite(std::uint8_t pin, std::uint8_t value) {
  if (pin >= 49) return;
  native::GpioPin& p = board.gpio[pin];
  // Arduino-ESP32 3.3.12 (esp32-hal-gpio.c, __digitalWrite) ignores a pin the
  // peripheral manager doesn't know yet, that is one never given to
  // pinMode(): the latch keeps its reset value, 0. Only gpio_set_level()
  // (ESP-IDF) sets the latch of a pin that isn't an output yet.
  if (!p.configured) return;
  p.latch = value ? HIGH : LOW;
  if (pin == native::kLoraNssPin && p.output && p.latch == LOW) {
    ++board.safety.nssDrivenLow;
  }
}

int digitalRead(std::uint8_t pin) {
  if (pin == native::kKeyboardIntPin) {
    return board.tca.intAsserted() ? LOW : HIGH;  // open drain, pulled up
  }
  return pin < 49 ? board.gpio[pin].latch : LOW;
}

esp_err_t gpio_set_level(gpio_num_t gpio, std::uint32_t level) {
  const int pin = static_cast<int>(gpio);
  if (pin < 0 || pin >= 49) return -1;
  native::GpioPin& p = board.gpio[pin];
  p.latch = level ? HIGH : LOW;
  if (pin == native::kLoraNssPin && p.output && p.latch == LOW) {
    ++board.safety.nssDrivenLow;
  }
  return ESP_OK;
}

HWCDC HWCDCSerial;

std::size_t HWCDC::setTxBufferSize(std::size_t bytes) {
  board.serial.txCapacity = bytes;
  return bytes;
}
void HWCDC::setTxTimeoutMs(std::uint32_t) {}

int HWCDC::availableForWrite() {
  const native::SerialPort& s = board.serial;
  return static_cast<int>(s.txCapacity > s.ring.size() ? s.txCapacity - s.ring.size() : 0);
}

// HWCDC::write and flushTXBuffer (HWCDC.cpp, Arduino-ESP32 3.3.12) with the
// firmware's TX timeout of 0. Exact only while the ring's data doesn't wrap
// (README, Limits).
std::size_t HWCDC::write(const std::uint8_t* data, std::size_t size) {
  const native::Uncounted bookkeeping;
  native::SerialPort& s = board.serial;
  const char* bytes = reinterpret_cast<const char*>(data);
  if (s.host == native::Host::Reading) {
    native::serialBytes(bytes, size);
    return size;
  }
  const std::size_t room = s.txCapacity > s.ring.size() ? s.txCapacity - s.ring.size() : 0;
  if (s.host == native::Host::Stalled) {
    if (size > room) {
      s.bytesRefused += static_cast<std::uint32_t>(size);  // the send times out at once, whole
      return 0;
    }
  } else {
    // Not connected: make room by dropping the oldest queued bytes, then add
    // the new data. HWCDC keeps the first ring-length bytes of a longer write
    // (it shortens `size` before computing the offset), so this does too.
    if (size > s.txCapacity) size = s.txCapacity;
    while (s.ring.size() + size > s.txCapacity) {
      s.ring.pop_front();
      ++s.bytesDroppedOldest;
    }
  }
  s.ring.insert(s.ring.end(), bytes, bytes + size);
  return size;
}

int HWCDC::available() { return static_cast<int>(board.serial.rx.size()); }

int HWCDC::read() {
  if (board.serial.rx.empty()) return -1;
  const int b = board.serial.rx.front();
  board.serial.rx.pop_front();
  return b;
}

std::size_t HWCDC::println(const char* text) {
  const native::Uncounted bookkeeping;
  std::string line = text;
  line += "\r\n";
  return write(reinterpret_cast<const std::uint8_t*>(line.data()), line.size());
}

std::size_t HWCDC::printf(const char* format, ...) {
  va_list args;
  va_start(args, format);
  const std::size_t n = vprintf(format, args);
  va_end(args);
  return n;
}

std::size_t HWCDC::vprintf(const char* format, va_list args) {
  char buf[1024];
  const int n = std::vsnprintf(buf, sizeof buf, format, args);
  if (n <= 0) return 0;
  const std::size_t len = static_cast<std::size_t>(n) < sizeof buf ? static_cast<std::size_t>(n) : sizeof buf - 1;
  return write(reinterpret_cast<const std::uint8_t*>(buf), len);
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) {
  // The host stack says nothing about the loop task's: a fixed, obviously
  // synthetic figure, so a status line never looks like a measurement.
  return 4321;
}

// --- SPI and SD --------------------------------------------------------------

SPIClass SPI;

void SPIClass::begin(std::int8_t, std::int8_t, std::int8_t, std::int8_t) {
  if (!native::nssDeselected()) ++board.safety.spiBeginWithoutNss;
}

fs::SDFS SD;

bool fs::SDFS::begin(std::uint8_t, SPIClass&, std::uint32_t, const char* mountpoint, std::uint8_t, bool formatIfEmpty) {
  native::SdCardModel& sd = board.sd;
  if (!native::nssDeselected()) ++board.safety.sdBeginWithoutNss;
  if (formatIfEmpty) ++sd.formatRequests;
  if (sd.mounted) {
    // Arduino-ESP32's SD.begin() returns at once while a mount exists, even a
    // stale one (SD.cpp): the caller must end() first.
    ++sd.beginWhileMounted;
    return true;
  }
  if (!sd.present) {
    ++sd.mountFailures;
    return false;
  }
  sd.mounted = true;
  sd.mountGeneration = sd.cardGeneration;
  sd.mountPoint = mountpoint;
  ++sd.mounts;
  return true;
}

void fs::SDFS::end() { board.sd.mounted = false; }

// --- ESP-IDF ----------------------------------------------------------------

std::size_t heap_caps_get_total_size(std::uint32_t) { return board.heap.budget; }
std::size_t heap_caps_get_free_size(std::uint32_t) {
  return board.heap.live < board.heap.budget ? board.heap.budget - board.heap.live : 0;
}
std::size_t heap_caps_get_largest_free_block(std::uint32_t caps) { return heap_caps_get_free_size(caps); }
std::size_t heap_caps_get_minimum_free_size(std::uint32_t) {
  return board.heap.peak < board.heap.budget ? board.heap.budget - board.heap.peak : 0;
}

std::uint32_t esp_random() {
  // xorshift32: the same sequence for the same --boot-id.
  std::uint32_t x = board.randomState ? board.randomState : 0x5eed0001;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  board.randomState = x;
  return x;
}

esp_reset_reason_t esp_reset_reason() { return static_cast<esp_reset_reason_t>(board.config.resetReason); }

void esp_restart() {
  std::fprintf(stderr, "native: esp_restart()\n");
  native::closeLogs();
  if (board.onRestart != nullptr) board.onRestart();
  std::_Exit(native::kExitSoftwareReset);
}

// --- M5Unified / M5Cardputer stand-ins ---------------------------------------

m5::I2C_Class m5::In_I2C;
m5::M5Unified M5;
m5::M5_CARDPUTER M5Cardputer;

bool m5::I2C_Class::readRegister(std::uint8_t address, std::uint8_t reg, std::uint8_t* result, std::size_t length,
                                 std::uint32_t) const {
  if (board.i2cFailuresLeft > 0) {
    --board.i2cFailuresLeft;
    return false;
  }
  if (address != native::kTcaAddress) return false;  // nothing else answers
  for (std::size_t i = 0; i < length; ++i) {
    board.tca.read(reg, result[i]);
  }
  return true;
}

bool m5::I2C_Class::writeRegister8(std::uint8_t address, std::uint8_t reg, std::uint8_t data, std::uint32_t) const {
  if (board.i2cFailuresLeft > 0) {
    --board.i2cFailuresLeft;
    return false;
  }
  if (address != native::kTcaAddress) return false;
  return board.tca.write(reg, data);
}

void m5::M5Unified::begin(config_t) {
  m5gfx::detect_config_t detect;
  detect.fixed_board = static_cast<m5gfx::board_t>(BOARD_ID);
  Display.setDetectConfig(detect);
  const bool accounting = board.heap.accounting;
  board.heap.accounting = false;  // the SDL panel's buffers aren't the device's
  Display.init();
  board.heap.accounting = accounting;
}

void m5::M5_CARDPUTER::begin(M5Unified::config_t cfg, bool enableKeyboard) {
  M5.begin(cfg);
  board.keyboardLibraryStarted = enableKeyboard;
}

// --- flash_guard.hpp ---------------------------------------------------------
// The firmware's flash guard is a set of link-time wraps of ESP-IDF entry
// points (flash_guard.cpp); none of them exists natively. These report what
// the native board can see: no flash at all, and SD formats asked for.

namespace tandem::cardputer {
std::uint32_t refusedFlashWrites() { return 0; }
std::uint32_t refusedFormats() { return board.sd.formatRequests; }
}  // namespace tandem::cardputer

// --- Heap accounting ----------------------------------------------------------
// Every operator new/delete in the process is counted against the budget. A
// 16-byte header keeps the size for delete and the alignment malloc gives.

namespace {
constexpr std::size_t kHeader = 16;

// Header: the size, then whether it was counted.
void* countedAlloc(std::size_t size) {
  void* raw = std::malloc(size + kHeader);
  if (raw == nullptr) return nullptr;
  const std::size_t counted = board.heap.accounting ? 1 : 0;
  std::memcpy(raw, &size, sizeof size);
  std::memcpy(static_cast<char*>(raw) + sizeof size, &counted, sizeof counted);
  if (counted) {
    board.heap.live += size;
    if (board.heap.live > board.heap.peak) board.heap.peak = board.heap.live;
    ++board.heap.allocations;
  }
  return static_cast<char*>(raw) + kHeader;
}

void countedFree(void* p) {
  if (p == nullptr) return;
  void* raw = static_cast<char*>(p) - kHeader;
  std::size_t size = 0;
  std::size_t counted = 0;
  std::memcpy(&size, raw, sizeof size);
  std::memcpy(&counted, static_cast<char*>(raw) + sizeof size, sizeof counted);
  if (counted) {
    board.heap.live -= size;
    ++board.heap.frees;
  }
  std::free(raw);
}
}  // namespace

void* operator new(std::size_t size) {
  void* p = countedAlloc(size);
  if (p == nullptr) throw std::bad_alloc();
  return p;
}
void* operator new[](std::size_t size) { return operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return countedAlloc(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return countedAlloc(size); }
void operator delete(void* p) noexcept { countedFree(p); }
void operator delete[](void* p) noexcept { countedFree(p); }
void operator delete(void* p, std::size_t) noexcept { countedFree(p); }
void operator delete[](void* p, std::size_t) noexcept { countedFree(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { countedFree(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { countedFree(p); }

#pragma once

// Native experiment: the slice of the Arduino-ESP32 3.3 API that
// firmware/cardputer/src calls, backed by the virtual board
// (board/virtual_board.cpp). Deliberately incomplete: a call the firmware
// starts to make shows up here as a compile error, not as a silent no-op.

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "esp_err.h"

// Arduino-ESP32's values (esp32-hal-gpio.h).
#define INPUT 0x01
#define OUTPUT 0x03
#define LOW 0x0
#define HIGH 0x1

// 32-bit on the ESP32 (unsigned long is 32 bits on Xtensa), so they wrap as
// on the device: millis() after about 49.7 days, micros() after about 71.6
// minutes. The virtual clock can start near a wrap (--start-ms).
std::uint32_t millis();
std::uint32_t micros();
// Advances the virtual clock; never sleeps.
void delay(std::uint32_t ms);

void pinMode(std::uint8_t pin, std::uint8_t mode);
void digitalWrite(std::uint8_t pin, std::uint8_t value);
int digitalRead(std::uint8_t pin);

// Print's number bases (Print.h).
#define DEC 10
#define HEX 16
#define OCT 8
#define BIN 2

// The USB-Serial/JTAG port (HWCDC), as the firmware uses it. Output goes to
// the virtual board's serial log; input comes from the scenario (@ask) or a
// host bridged to the port (harness/bridge.cpp).
class HWCDC {
 public:
  std::size_t setTxBufferSize(std::size_t bytes);
  void setTxTimeoutMs(std::uint32_t ms);
  int availableForWrite();
  std::size_t write(const std::uint8_t* data, std::size_t size);
  int available();
  int read();
  std::size_t println(const char* text);
  std::size_t printf(const char* format, ...) __attribute__((format(printf, 2, 3)));

  // Print's text and integer overloads (Print.h), so a new Serial.print() builds here as on
  // the device. Written for this fake to Print's behaviour: an unsigned value in base 0 is
  // sent as its low byte, any other base is cut to 8 bits and one below 2 is decimal, and
  // only base 10 gives a negative number a sign. One difference: long is 64-bit here and
  // 32-bit on the device, so a negative long in another base prints 64 bits, not 32. No
  // floating-point overloads: Print rounds differently from printf.
  std::size_t print(const char* text) { return write(reinterpret_cast<const std::uint8_t*>(text), std::strlen(text)); }
  std::size_t print(char c) { return write(reinterpret_cast<const std::uint8_t*>(&c), 1); }
  std::size_t print(unsigned char n, int base = DEC) { return printUnsigned(n, base); }
  std::size_t print(int n, int base = DEC) { return printSigned(n, base); }
  std::size_t print(unsigned int n, int base = DEC) { return printUnsigned(n, base); }
  std::size_t print(long n, int base = DEC) { return printSigned(n, base); }
  std::size_t print(unsigned long n, int base = DEC) { return printUnsigned(n, base); }
  std::size_t print(long long n, int base = DEC) { return printSigned(n, base); }
  std::size_t print(unsigned long long n, int base = DEC) { return printUnsigned(n, base); }
  std::size_t println() { return print("\r\n"); }
  std::size_t println(char c) { return print(c) + println(); }
  std::size_t println(unsigned char n, int base = DEC) { return print(n, base) + println(); }
  std::size_t println(int n, int base = DEC) { return print(n, base) + println(); }
  std::size_t println(unsigned int n, int base = DEC) { return print(n, base) + println(); }
  std::size_t println(long n, int base = DEC) { return print(n, base) + println(); }
  std::size_t println(unsigned long n, int base = DEC) { return print(n, base) + println(); }
  std::size_t println(long long n, int base = DEC) { return print(n, base) + println(); }
  std::size_t println(unsigned long long n, int base = DEC) { return print(n, base) + println(); }
  std::size_t vprintf(const char* format, va_list args) __attribute__((format(printf, 2, 0)));

 private:
  template <typename U>
  std::size_t printDigits(U n, int base) {
    unsigned b = static_cast<std::uint8_t>(base);
    if (b < 2) b = 10;
    char buf[8 * sizeof(U)];
    std::size_t at = sizeof buf;
    do {
      const unsigned digit = static_cast<unsigned>(n % b);
      buf[--at] = static_cast<char>(digit < 10 ? '0' + digit : 'A' + digit - 10);
      n /= b;
    } while (n != 0);
    return write(reinterpret_cast<const std::uint8_t*>(buf + at), sizeof buf - at);
  }
  template <typename U>
  std::size_t printUnsigned(U n, int base) {
    if (base == 0) return print(static_cast<char>(n));
    return printDigits(n, base);
  }
  template <typename S>
  std::size_t printSigned(S n, int base) {
    using U = std::make_unsigned_t<S>;
    if (base == DEC && n < 0) return print('-') + printDigits(static_cast<U>(U{0} - static_cast<U>(n)), base);
    return printDigits(static_cast<U>(n), base);
  }
};
// As in Arduino-ESP32 with USB CDC on boot over the USB-Serial/JTAG
// controller (HardwareSerial.h): `Serial` names the HWCDC object, so code
// that redefines the macro (the test build's glue) still reaches the port.
extern HWCDC HWCDCSerial;
#define Serial HWCDCSerial

// FreeRTOS, which Arduino.h brings in on the device.
using UBaseType_t = unsigned int;
using TaskHandle_t = void*;
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task);

// Arduino-ESP32 sizes the loop task's stack with this; natively the loop runs
// on the harness's own thread, so only the value is checked.
#define SET_LOOP_TASK_STACK_SIZE(bytes) static_assert((bytes) >= 8192, "loop task stack")

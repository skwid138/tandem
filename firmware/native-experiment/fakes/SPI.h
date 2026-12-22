#pragma once

// Native experiment: Arduino-ESP32's SPIClass, as far as the firmware uses it.
// The virtual board records begin() so the radio-deselect check can run.

#include <cstdint>

class SPIClass {
 public:
  void begin(std::int8_t sck = -1, std::int8_t miso = -1, std::int8_t mosi = -1, std::int8_t ss = -1);
};
extern SPIClass SPI;

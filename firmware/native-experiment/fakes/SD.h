#pragma once

// Native experiment: Arduino-ESP32's SD library, as far as the firmware uses
// it. begin() "mounts" the virtual card (a host directory) at the mount point
// the firmware names; the file calls under it are redirected by
// board/native_vfs.cpp, like ESP-IDF's VFS dispatches by path prefix.

#include <cstdint>

#include "SPI.h"

namespace fs {
class SDFS {
 public:
  bool begin(std::uint8_t ssPin, SPIClass& spi, std::uint32_t frequency, const char* mountpoint, std::uint8_t maxFiles,
             bool formatIfEmpty);
  void end();
};
}  // namespace fs
extern fs::SDFS SD;

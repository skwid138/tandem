#pragma once

// Native experiment: a thin stand-in for M5Unified 0.3.1, only what
// firmware/cardputer/src uses. The display is the real M5GFX 0.3.1 on its SDL
// panel; the internal I2C bus (G8/G9) goes to the virtual board's TCA8418.
// Why not the real M5Unified PC build: its I2C goes through M5GFX's SDL
// stubs, which fail every transfer (lgfx/v1/platforms/sdl/common.inl), so the
// firmware's keyboard could not be driven.

#include <M5GFX.h>

#include <cstddef>
#include <cstdint>

namespace m5 {

class I2C_Class {
 public:
  bool readRegister(std::uint8_t address, std::uint8_t reg, std::uint8_t* result, std::size_t length,
                    std::uint32_t freq) const;
  bool writeRegister8(std::uint8_t address, std::uint8_t reg, std::uint8_t data, std::uint32_t freq) const;
};
extern I2C_Class In_I2C;

class M5Unified {
 public:
  // The fields the firmware sets, named as in M5Unified 0.3.1's config_t.
  struct config_t {
    std::uint32_t serial_baudrate = 0;
    std::uint8_t external_speaker_value = 0x00;
    std::uint16_t external_display_value = 0xFFFF;
    bool internal_imu = true;
    bool internal_rtc = true;
    bool internal_mic = true;
    bool internal_spk = true;
    bool external_imu = false;
    bool external_rtc = false;
  };

  config_t config() const { return config_t(); }
  // Like M5Unified::begin for a fixed board: the display's detect config takes
  // BOARD_ID, then Display.init().
  void begin(config_t cfg);

  // Allocated once and never destroyed. M5GFX's SDL panel removes itself from
  // a file-static list in its destructor (Panel_sdl.inl), and M5 is built
  // before that list, so at exit the list is destroyed first. libc++ leaves a
  // destroyed list empty, so a member Display went unnoticed with Apple clang;
  // libstdc++ leaves it pointing at freed nodes, and glibc aborted the process
  // (double free, exit 134) after the report was written.
  M5GFX& Display = *new M5GFX;
  I2C_Class& In_I2C = m5::In_I2C;
};

}  // namespace m5

extern m5::M5Unified M5;

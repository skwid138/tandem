// Keeps the firmware flash-silent. Under Launcher the game shares the flash
// with Launcher and MeshCore, whose NVS, otadata and core-dump partitions must
// not change because a game ran. The precompiled Arduino-ESP32 3.3.12 core
// would otherwise write flash on its own:
//
// - initArduino() calls nvs_flash_init() and erases the whole NVS partition
//   if it reports NO_FREE_PAGES or NEW_VERSION_FOUND (esp32-hal-misc.c).
// - With CONFIG_APP_ROLLBACK_ENABLE (set in the ESP32-S3 libs), initArduino()
//   marks a PENDING_VERIFY app valid, which writes otadata.
// - CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH is set, so a crash erases and writes
//   the coredump partition if the partition table has one.
//
// The first two are switched off below. As a backstop, the linker routes the
// flash write and erase entry points to stubs that refuse (the -Wl,--wrap
// flags in platformio.ini), so nothing in this image can write the flash
// through ESP-IDF. Evidence: docs/research/embedded-platform.md.

#include "flash_guard.hpp"

#include <esp_attr.h>
#include <esp_err.h>
#include <esp_flash.h>
#include <esp_partition.h>
#include <ff.h>

namespace {
// Counts refused attempts since boot, for the status lines. DRAM, because the
// stubs may run with the flash cache disabled (e.g. from the panic handler).
DRAM_ATTR volatile std::uint32_t s_refused = 0;
volatile std::uint32_t s_refusedFormats = 0;
}  // namespace

namespace tandem::cardputer {
std::uint32_t refusedFlashWrites() { return s_refused; }
std::uint32_t refusedFormats() { return s_refusedFormats; }
}  // namespace tandem::cardputer

extern "C" {

// Arduino's hook (weak in esp32-hal-misc.c): true skips the rollback check and
// so never marks the running app valid in otadata.
bool verifyRollbackLater() { return true; }

// NVS is never used. Not initialising it also avoids Arduino's erase path and
// the RAM NVS would take.
esp_err_t __wrap_nvs_flash_init(void) { return ESP_OK; }

// The stubs must not log: they may run where logging is unsafe.
IRAM_ATTR esp_err_t __wrap_esp_flash_write(esp_flash_t*, const void*, uint32_t, uint32_t) {
  s_refused = s_refused + 1;
  return ESP_ERR_NOT_SUPPORTED;
}
IRAM_ATTR esp_err_t __wrap_esp_flash_write_encrypted(esp_flash_t*, uint32_t, const void*, uint32_t) {
  s_refused = s_refused + 1;
  return ESP_ERR_NOT_SUPPORTED;
}
IRAM_ATTR esp_err_t __wrap_esp_flash_erase_region(esp_flash_t*, uint32_t, uint32_t) {
  s_refused = s_refused + 1;
  return ESP_ERR_NOT_SUPPORTED;
}
IRAM_ATTR esp_err_t __wrap_esp_flash_erase_chip(esp_flash_t*) {
  s_refused = s_refused + 1;
  return ESP_ERR_NOT_SUPPORTED;
}
IRAM_ATTR esp_err_t __wrap_esp_partition_write(const esp_partition_t*, size_t, const void*, size_t) {
  s_refused = s_refused + 1;
  return ESP_ERR_NOT_SUPPORTED;
}
IRAM_ATTR esp_err_t __wrap_esp_partition_write_raw(const esp_partition_t*, size_t, const void*, size_t) {
  s_refused = s_refused + 1;
  return ESP_ERR_NOT_SUPPORTED;
}
IRAM_ATTR esp_err_t __wrap_esp_partition_erase_range(const esp_partition_t*, size_t, size_t) {
  s_refused = s_refused + 1;
  return ESP_ERR_NOT_SUPPORTED;
}

// The SD card is the player's, holding their saves: never format it.
// Arduino's SD.begin() calls f_mkfs when format_if_empty is true; the
// firmware passes false, and this stub makes that a guarantee.
FRESULT __wrap_f_mkfs(const TCHAR*, const MKFS_PARM*, void*, UINT) {
  s_refusedFormats = s_refusedFormats + 1;
  return FR_DENIED;
}

}  // extern "C"

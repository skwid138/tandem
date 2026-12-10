#pragma once

// TANDEM_FIRMWARE_VERSION is "X.Y.Z+g<commit>", with ".dirty" appended when
// the working tree had any change. scripts/version.py defines it from
// platformio.ini's custom_firmware_version and Git.
#ifndef TANDEM_FIRMWARE_VERSION
#define TANDEM_FIRMWARE_VERSION "0.0.0+gunknown"
#endif

namespace tandem::cardputer {
inline constexpr const char* kFirmwareVersion = TANDEM_FIRMWARE_VERSION;
}  // namespace tandem::cardputer

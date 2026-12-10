#pragma once

#include <cstdint>

namespace tandem::cardputer {

// How many flash writes or erases the link-time guard refused since boot
// (flash_guard.cpp). Expected to stay 0; anything else is worth a look.
std::uint32_t refusedFlashWrites();

// How many SD-card formats (f_mkfs) the guard refused since boot.
std::uint32_t refusedFormats();

}  // namespace tandem::cardputer

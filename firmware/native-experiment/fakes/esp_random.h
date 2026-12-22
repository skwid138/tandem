#pragma once

// Native experiment: deterministic per instance (--boot-id).
#include <cstdint>
std::uint32_t esp_random();

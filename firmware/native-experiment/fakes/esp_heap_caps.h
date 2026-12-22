#pragma once

// Native experiment: ESP-IDF's heap queries. The virtual board answers them
// from an accounting model (every operator new/delete counted against a fixed
// budget), not from ESP-IDF's allocator: there is no fragmentation, so
// "largest free block" equals "free".

#include <cstddef>
#include <cstdint>

#define MALLOC_CAP_8BIT (1 << 2)
#define MALLOC_CAP_INTERNAL (1 << 11)

std::size_t heap_caps_get_total_size(std::uint32_t caps);
std::size_t heap_caps_get_free_size(std::uint32_t caps);
std::size_t heap_caps_get_largest_free_block(std::uint32_t caps);
std::size_t heap_caps_get_minimum_free_size(std::uint32_t caps);

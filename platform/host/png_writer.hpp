#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

#include "tandem/framebuffer.hpp"

namespace tandem::host {

// Encodes a frame as an 8-bit RGB PNG, 240 x 135. RGB565 channels are widened
// by bit replication, so full white stays 255 and black stays 0.
//
// The image data uses deflate's "stored" (uncompressed) blocks: about 95 KB
// per frame instead of a few KB, but no zlib dependency and a format simple
// enough to verify by hand. Screenshots are a development aid, so size does
// not matter.
std::string encodePng(const Framebuffer& frame);

// Writes encodePng(frame) to `path`, creating parent directories. Returns
// false on any failure.
bool writePng(const Framebuffer& frame, const std::filesystem::path& path);

// The checksums PNG needs, exposed so tests can check them against published
// vectors. crc32 is the ISO-HDLC CRC used by PNG chunks and gzip; adler32 is
// zlib's.
std::uint32_t crc32(const void* data, std::size_t size, std::uint32_t crc = 0);
std::uint32_t adler32(const void* data, std::size_t size, std::uint32_t adler = 1);

}  // namespace tandem::host

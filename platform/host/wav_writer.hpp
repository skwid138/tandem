#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace tandem::host {

// A canonical WAV file: a 44-byte RIFF header, then 16-bit signed mono PCM,
// little-endian. Enough for listening to the engine's cue sounds.
std::string encodeWav(const std::int16_t* samples, std::size_t count, std::uint32_t sampleRate);

// Writes encodeWav(...) to `path`, creating parent directories. Returns
// false on any failure.
bool writeWav(const std::int16_t* samples, std::size_t count, std::uint32_t sampleRate,
              const std::filesystem::path& path);

}  // namespace tandem::host

#include "wav_writer.hpp"

#include <fstream>
#include <system_error>

namespace tandem::host {

namespace {

void putLe16(std::string& out, std::uint16_t v) {
  out.push_back(static_cast<char>(v & 0xFFu));
  out.push_back(static_cast<char>(v >> 8));
}

void putLe32(std::string& out, std::uint32_t v) {
  for (int shift = 0; shift < 32; shift += 8) {
    out.push_back(static_cast<char>((v >> shift) & 0xFFu));
  }
}

}  // namespace

std::string encodeWav(const std::int16_t* samples, std::size_t count, std::uint32_t sampleRate) {
  const auto dataBytes = static_cast<std::uint32_t>(count * 2);
  std::string wav;
  wav.reserve(44 + dataBytes);
  wav += "RIFF";
  putLe32(wav, 36 + dataBytes);
  wav += "WAVEfmt ";
  putLe32(wav, 16);              // fmt chunk size
  putLe16(wav, 1);               // PCM
  putLe16(wav, 1);               // mono
  putLe32(wav, sampleRate);
  putLe32(wav, sampleRate * 2);  // bytes per second
  putLe16(wav, 2);               // bytes per frame
  putLe16(wav, 16);              // bits per sample
  wav += "data";
  putLe32(wav, dataBytes);
  for (std::size_t i = 0; i < count; ++i) {
    putLe16(wav, static_cast<std::uint16_t>(samples[i]));
  }
  return wav;
}

bool writeWav(const std::int16_t* samples, std::size_t count, std::uint32_t sampleRate,
              const std::filesystem::path& path) {
  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
      return false;
    }
  }
  const std::string wav = encodeWav(samples, count, sampleRate);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    return false;
  }
  out.write(wav.data(), static_cast<std::streamsize>(wav.size()));
  out.flush();
  return static_cast<bool>(out);
}

}  // namespace tandem::host

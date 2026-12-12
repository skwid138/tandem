#include <doctest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "wav_writer.hpp"

namespace fs = std::filesystem;

namespace {

std::uint32_t le32(const std::string& s, std::size_t at) {
  return std::uint32_t{static_cast<std::uint8_t>(s[at])} | (std::uint32_t{static_cast<std::uint8_t>(s[at + 1])} << 8) |
         (std::uint32_t{static_cast<std::uint8_t>(s[at + 2])} << 16) |
         (std::uint32_t{static_cast<std::uint8_t>(s[at + 3])} << 24);
}

std::uint16_t le16(const std::string& s, std::size_t at) {
  return static_cast<std::uint16_t>(std::uint32_t{static_cast<std::uint8_t>(s[at])} |
                                    (std::uint32_t{static_cast<std::uint8_t>(s[at + 1])} << 8));
}

}  // namespace

TEST_CASE("a WAV file is a 44-byte RIFF header and little-endian 16-bit mono samples") {
  const std::vector<std::int16_t> samples = {0, 1, -1, 32767, -32768};
  const std::string wav = tandem::host::encodeWav(samples.data(), samples.size(), 48000);
  REQUIRE(wav.size() == 44 + 10);
  CHECK(wav.compare(0, 4, "RIFF") == 0);
  CHECK(le32(wav, 4) == 36 + 10);
  CHECK(wav.compare(8, 8, "WAVEfmt ") == 0);
  CHECK(le32(wav, 16) == 16);      // fmt chunk size
  CHECK(le16(wav, 20) == 1);       // PCM
  CHECK(le16(wav, 22) == 1);       // mono
  CHECK(le32(wav, 24) == 48000);   // sample rate
  CHECK(le32(wav, 28) == 96000);   // bytes per second
  CHECK(le16(wav, 32) == 2);       // block align
  CHECK(le16(wav, 34) == 16);      // bits per sample
  CHECK(wav.compare(36, 4, "data") == 0);
  CHECK(le32(wav, 40) == 10);
  CHECK(le16(wav, 44) == 0);
  CHECK(le16(wav, 46) == 1);
  CHECK(le16(wav, 48) == 0xFFFF);
  CHECK(le16(wav, 50) == 0x7FFF);
  CHECK(le16(wav, 52) == 0x8000);
}

TEST_CASE("writeWav creates parent directories and reports failure") {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path dir = fs::temp_directory_path() / ("tandem-wav-test-" + std::to_string(stamp));
  const std::int16_t samples[3] = {1, 2, 3};
  CHECK(tandem::host::writeWav(samples, 3, 16000, dir / "a" / "b.wav"));
  std::ifstream in(dir / "a" / "b.wav", std::ios::binary);
  const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  CHECK(data == tandem::host::encodeWav(samples, 3, 16000));
  // A directory where the file should go: refused.
  fs::create_directories(dir / "taken.wav");
  CHECK_FALSE(tandem::host::writeWav(samples, 3, 16000, dir / "taken.wav"));
  std::error_code ec;
  fs::remove_all(dir, ec);
}

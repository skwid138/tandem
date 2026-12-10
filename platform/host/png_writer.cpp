#include "png_writer.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <system_error>

namespace tandem::host {

namespace {

constexpr std::size_t kMaxStoredBlock = 65535;  // deflate's LEN field is 16 bits

std::array<std::uint32_t, 256> makeCrcTable() {
  std::array<std::uint32_t, 256> table{};
  for (std::uint32_t n = 0; n < 256; ++n) {
    std::uint32_t c = n;
    for (int k = 0; k < 8; ++k) {
      c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    table[n] = c;
  }
  return table;
}

void putBe32(std::string& out, std::uint32_t v) {
  out.push_back(static_cast<char>((v >> 24) & 0xFFu));
  out.push_back(static_cast<char>((v >> 16) & 0xFFu));
  out.push_back(static_cast<char>((v >> 8) & 0xFFu));
  out.push_back(static_cast<char>(v & 0xFFu));
}

void putChunk(std::string& out, const char type[4], const std::string& data) {
  putBe32(out, static_cast<std::uint32_t>(data.size()));
  const std::size_t typeAt = out.size();
  out.append(type, 4);
  out += data;
  putBe32(out, crc32(out.data() + typeAt, 4 + data.size()));
}

// Widens a 5- or 6-bit channel to 8 bits by repeating its high bits, the
// standard expansion that maps the maximum to 255 exactly.
std::uint8_t widen5(unsigned v) { return static_cast<std::uint8_t>((v << 3) | (v >> 2)); }
std::uint8_t widen6(unsigned v) { return static_cast<std::uint8_t>((v << 2) | (v >> 4)); }

}  // namespace

std::uint32_t crc32(const void* data, std::size_t size, std::uint32_t crc) {
  static const auto table = makeCrcTable();
  const auto* p = static_cast<const std::uint8_t*>(data);
  std::uint32_t c = crc ^ 0xFFFFFFFFu;
  for (std::size_t i = 0; i < size; ++i) {
    c = table[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
  }
  return c ^ 0xFFFFFFFFu;
}

std::uint32_t adler32(const void* data, std::size_t size, std::uint32_t adler) {
  constexpr std::uint32_t kMod = 65521;
  const auto* p = static_cast<const std::uint8_t*>(data);
  std::uint32_t a = adler & 0xFFFFu;
  std::uint32_t b = (adler >> 16) & 0xFFFFu;
  for (std::size_t i = 0; i < size; ++i) {
    a = (a + p[i]) % kMod;
    b = (b + a) % kMod;
  }
  return (b << 16) | a;
}

std::string encodePng(const Framebuffer& frame) {
  const int width = frame.width();
  const int height = frame.height();

  // Raw scanlines: filter type 0 (None), then RGB triples.
  std::string raw;
  raw.reserve(static_cast<std::size_t>(height) * (1 + static_cast<std::size_t>(width) * 3));
  for (int y = 0; y < height; ++y) {
    raw.push_back('\0');
    for (int x = 0; x < width; ++x) {
      const unsigned p = frame.pixel(x, y);
      raw.push_back(static_cast<char>(widen5((p >> 11) & 0x1Fu)));
      raw.push_back(static_cast<char>(widen6((p >> 5) & 0x3Fu)));
      raw.push_back(static_cast<char>(widen5(p & 0x1Fu)));
    }
  }

  // zlib stream: header (deflate, 32K window, no dictionary, check bits),
  // stored blocks, then the Adler-32 of the raw data.
  std::string z;
  z.push_back(static_cast<char>(0x78));
  z.push_back(static_cast<char>(0x01));
  std::size_t at = 0;
  do {
    const std::size_t len = std::min(kMaxStoredBlock, raw.size() - at);
    const bool last = at + len == raw.size();
    z.push_back(static_cast<char>(last ? 1 : 0));  // BFINAL, BTYPE = 00
    z.push_back(static_cast<char>(len & 0xFFu));
    z.push_back(static_cast<char>((len >> 8) & 0xFFu));
    z.push_back(static_cast<char>(~len & 0xFFu));
    z.push_back(static_cast<char>((~len >> 8) & 0xFFu));
    z.append(raw, at, len);
    at += len;
  } while (at < raw.size());
  putBe32(z, adler32(raw.data(), raw.size()));

  std::string ihdr;
  putBe32(ihdr, static_cast<std::uint32_t>(width));
  putBe32(ihdr, static_cast<std::uint32_t>(height));
  ihdr.push_back(8);  // bit depth
  ihdr.push_back(2);  // colour type: truecolour
  ihdr.push_back(0);  // compression: deflate
  ihdr.push_back(0);  // filter method: adaptive
  ihdr.push_back(0);  // interlace: none

  std::string png("\x89PNG\r\n\x1a\n", 8);
  putChunk(png, "IHDR", ihdr);
  putChunk(png, "IDAT", z);
  putChunk(png, "IEND", std::string());
  return png;
}

bool writePng(const Framebuffer& frame, const std::filesystem::path& path) {
  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
      return false;
    }
  }
  const std::string png = encodePng(frame);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    return false;
  }
  out.write(png.data(), static_cast<std::streamsize>(png.size()));
  out.flush();
  return static_cast<bool>(out);
}

}  // namespace tandem::host

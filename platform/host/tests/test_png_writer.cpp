#include <doctest.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "png_writer.hpp"

namespace fs = std::filesystem;
using tandem::Framebuffer;
using tandem::rgb565;

namespace {

std::uint32_t be32(const std::string& s, std::size_t at) {
  return (std::uint32_t{static_cast<std::uint8_t>(s[at])} << 24) |
         (std::uint32_t{static_cast<std::uint8_t>(s[at + 1])} << 16) |
         (std::uint32_t{static_cast<std::uint8_t>(s[at + 2])} << 8) |
         std::uint32_t{static_cast<std::uint8_t>(s[at + 3])};
}

std::uint8_t byteAt(const std::string& s, std::size_t at) { return static_cast<std::uint8_t>(s.at(at)); }

struct Chunk {
  std::string type;
  std::string data;
  bool crcOk = false;
};

// Splits a PNG into chunks, checking each chunk's CRC. Fails the test on a
// structural problem.
std::vector<Chunk> readChunks(const std::string& png) {
  static const char kSignature[] = {'\x89', 'P', 'N', 'G', '\r', '\n', '\x1a', '\n'};
  REQUIRE(png.size() >= 8);
  REQUIRE(std::memcmp(png.data(), kSignature, 8) == 0);
  std::vector<Chunk> chunks;
  std::size_t at = 8;
  while (at < png.size()) {
    REQUIRE(at + 12 <= png.size());
    const std::uint32_t length = be32(png, at);
    REQUIRE(at + 12 + length <= png.size());
    Chunk c;
    c.type = png.substr(at + 4, 4);
    c.data = png.substr(at + 8, length);
    const std::uint32_t stored = be32(png, at + 8 + length);
    c.crcOk = tandem::host::crc32(png.data() + at + 4, 4 + length) == stored;
    chunks.push_back(c);
    at += 12 + length;
  }
  REQUIRE(at == png.size());
  return chunks;
}

// Inflates a zlib stream made only of stored blocks, which is what the writer
// produces. Checks the zlib header and the Adler-32 trailer.
std::string inflateStored(const std::string& z) {
  REQUIRE(z.size() >= 6);
  const unsigned cmf = byteAt(z, 0);
  const unsigned flg = byteAt(z, 1);
  CHECK((cmf & 0x0Fu) == 8);  // deflate
  CHECK((cmf * 256 + flg) % 31 == 0);
  CHECK((flg & 0x20u) == 0);  // no preset dictionary
  std::string out;
  std::size_t at = 2;
  bool final = false;
  int blocks = 0;
  while (!final) {
    REQUIRE(at + 5 <= z.size());
    const unsigned header = byteAt(z, at);
    final = (header & 1u) != 0;
    REQUIRE(((header >> 1) & 3u) == 0);  // stored block
    const unsigned len = byteAt(z, at + 1) | (byteAt(z, at + 2) << 8);
    const unsigned nlen = byteAt(z, at + 3) | (byteAt(z, at + 4) << 8);
    REQUIRE((len ^ 0xFFFFu) == nlen);
    at += 5;
    REQUIRE(at + len <= z.size());
    out.append(z, at, len);
    at += len;
    ++blocks;
  }
  REQUIRE(at + 4 == z.size());
  CHECK(be32(z, at) == tandem::host::adler32(out.data(), out.size()));
  CHECK(blocks >= 2);  // 97,335 bytes of rows need more than one 65,535-byte block
  return out;
}

struct Decoded {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::string rows;  // filter byte + RGB per row
};

Decoded decode(const std::string& png) {
  const auto chunks = readChunks(png);
  REQUIRE(chunks.size() >= 3);
  CHECK(chunks.front().type == "IHDR");
  CHECK(chunks.back().type == "IEND");
  CHECK(chunks.back().data.empty());
  for (const auto& c : chunks) {
    CHECK_MESSAGE(c.crcOk, "bad CRC in chunk ", c.type);
  }
  const std::string& ihdr = chunks.front().data;
  REQUIRE(ihdr.size() == 13);
  Decoded d;
  d.width = be32(ihdr, 0);
  d.height = be32(ihdr, 4);
  CHECK(byteAt(ihdr, 8) == 8);   // bit depth
  CHECK(byteAt(ihdr, 9) == 2);   // truecolour RGB
  CHECK(byteAt(ihdr, 10) == 0);  // deflate
  CHECK(byteAt(ihdr, 11) == 0);  // adaptive filtering
  CHECK(byteAt(ihdr, 12) == 0);  // no interlace
  std::string idat;
  for (const auto& c : chunks) {
    if (c.type == "IDAT") {
      idat += c.data;
    }
  }
  d.rows = inflateStored(idat);
  return d;
}

struct Rgb {
  std::uint8_t r, g, b;
};

Rgb pixelAt(const Decoded& d, int x, int y) {
  const std::size_t stride = 1 + static_cast<std::size_t>(d.width) * 3;
  const std::size_t at = static_cast<std::size_t>(y) * stride + 1 + static_cast<std::size_t>(x) * 3;
  return Rgb{byteAt(d.rows, at), byteAt(d.rows, at + 1), byteAt(d.rows, at + 2)};
}

}  // namespace

TEST_CASE("crc32 and adler32 match the published check values") {
  const char* check = "123456789";
  CHECK(tandem::host::crc32(check, 9) == 0xCBF43926u);
  CHECK(tandem::host::crc32("", 0) == 0u);
  CHECK(tandem::host::adler32("Wikipedia", 9) == 0x11E60398u);
  CHECK(tandem::host::adler32("", 0) == 1u);
  // Incremental use gives the same result as one call.
  CHECK(tandem::host::crc32(check + 4, 5, tandem::host::crc32(check, 4)) == 0xCBF43926u);
  CHECK(tandem::host::adler32("pedia", 5, tandem::host::adler32("Wiki", 4)) == 0x11E60398u);
}

TEST_CASE("a frame encodes as a structurally valid 240x135 RGB PNG") {
  auto frame = std::make_unique<Framebuffer>();
  frame->fill(rgb565(16, 24, 40));
  const auto d = decode(tandem::host::encodePng(*frame));
  CHECK(d.width == 240);
  CHECK(d.height == 135);
  REQUIRE(d.rows.size() == 135u * (1 + 240 * 3));
  for (std::size_t row = 0; row < 135; ++row) {
    CHECK(byteAt(d.rows, row * (1 + 240 * 3)) == 0);  // filter type None
  }
}

TEST_CASE("pixels survive the round trip, widened by bit replication") {
  auto frame = std::make_unique<Framebuffer>();
  frame->fill(0x0000);
  frame->setPixel(0, 0, 0xFFFF);
  frame->setPixel(239, 0, rgb565(255, 0, 0));
  frame->setPixel(0, 134, rgb565(0, 255, 0));
  frame->setPixel(239, 134, rgb565(0, 0, 255));
  // 5-bit red 0b10000, 6-bit green 0b100000, 5-bit blue 0b00001.
  frame->setPixel(120, 67, static_cast<tandem::Rgb565>((0x10u << 11) | (0x20u << 5) | 0x01u));

  const auto d = decode(tandem::host::encodePng(*frame));
  const Rgb white = pixelAt(d, 0, 0);
  CHECK(white.r == 255);
  CHECK(white.g == 255);
  CHECK(white.b == 255);
  const Rgb red = pixelAt(d, 239, 0);
  CHECK((red.r == 255 && red.g == 0 && red.b == 0));
  const Rgb green = pixelAt(d, 0, 134);
  CHECK((green.r == 0 && green.g == 255 && green.b == 0));
  const Rgb blue = pixelAt(d, 239, 134);
  CHECK((blue.r == 0 && blue.g == 0 && blue.b == 255));
  const Rgb mid = pixelAt(d, 120, 67);
  CHECK(mid.r == 0x84);  // 10000 -> 10000100
  CHECK(mid.g == 0x82);  // 100000 -> 10000010
  CHECK(mid.b == 0x08);  // 00001 -> 00001000
  const Rgb black = pixelAt(d, 1, 1);
  CHECK((black.r == 0 && black.g == 0 && black.b == 0));
}

TEST_CASE("writePng creates parent directories and writes the encoded bytes") {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path dir = fs::temp_directory_path() / ("tandem-png-test-" + std::to_string(stamp));
  auto frame = std::make_unique<Framebuffer>();
  frame->fill(rgb565(200, 100, 50));
  const fs::path out = dir / "nested" / "shot.png";
  REQUIRE(tandem::host::writePng(*frame, out));
  std::ifstream in(out, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  CHECK(bytes == tandem::host::encodePng(*frame));

  // A path whose parent is a regular file cannot be created.
  CHECK_FALSE(tandem::host::writePng(*frame, out / "child.png"));
  std::error_code ec;
  fs::remove_all(dir, ec);
}

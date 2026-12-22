// Decoding the test protocol's frame dump (rle16 in base64), for the host
// tests: an independent reading of docs/research/test-build.md's format, not
// a copy of the encoder.
#pragma once

#include <doctest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace dumpcodec {

inline std::vector<std::uint8_t> decodeRle16(const std::vector<std::uint8_t>& in) {
  std::vector<std::uint8_t> out;
  std::size_t i = 0;
  while (i < in.size()) {
    const std::uint8_t h = in[i++];
    if (h < 0x80) {
      const std::size_t n = (h + 1u) * 2u;
      REQUIRE(i + n <= in.size());
      out.insert(out.end(), in.begin() + static_cast<long>(i), in.begin() + static_cast<long>(i + n));
      i += n;
    } else {
      REQUIRE(i + 2 <= in.size());
      for (int k = 0; k < h - 0x7E; ++k) {
        out.push_back(in[i]);
        out.push_back(in[i + 1]);
      }
      i += 2;
    }
  }
  return out;
}

inline std::vector<std::uint8_t> fromBase64(const std::string& s) {
  auto value = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  std::vector<std::uint8_t> out;
  REQUIRE(s.size() % 4 == 0);
  for (std::size_t i = 0; i < s.size(); i += 4) {
    int v[4];
    int pad = 0;
    for (int k = 0; k < 4; ++k) {
      if (s[i + static_cast<std::size_t>(k)] == '=') {
        v[k] = 0;
        ++pad;
      } else {
        v[k] = value(s[i + static_cast<std::size_t>(k)]);
        REQUIRE(v[k] >= 0);
      }
    }
    const std::uint32_t w = static_cast<std::uint32_t>((v[0] << 18) | (v[1] << 12) | (v[2] << 6) | v[3]);
    out.push_back(static_cast<std::uint8_t>(w >> 16));
    if (pad < 2) out.push_back(static_cast<std::uint8_t>(w >> 8));
    if (pad < 1) out.push_back(static_cast<std::uint8_t>(w));
  }
  return out;
}

inline std::vector<std::uint8_t> pixelBytes(const std::vector<std::uint16_t>& px) {
  std::vector<std::uint8_t> b;
  for (std::uint16_t p : px) {
    b.push_back(static_cast<std::uint8_t>(p & 0xFF));
    b.push_back(static_cast<std::uint8_t>(p >> 8));
  }
  return b;
}

}  // namespace dumpcodec

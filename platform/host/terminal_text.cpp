#include "terminal_text.hpp"

#include <cstdint>
#include <cstdio>

namespace tandem::host {

namespace {

// Decodes the valid UTF-8 sequence at text[i]. Returns its length, or 0 if
// the bytes there are not valid UTF-8 (bad lead or continuation byte,
// truncation, overlong form, surrogate, or beyond U+10FFFF).
std::size_t decodeUtf8(std::string_view text, std::size_t i, std::uint32_t& codePoint) {
  const auto byte = [&](std::size_t k) { return static_cast<unsigned char>(text[k]); };
  const unsigned lead = byte(i);
  std::size_t length = 0;
  std::uint32_t min = 0;
  if (lead >= 0xC2 && lead <= 0xDF) {
    length = 2;
    codePoint = lead & 0x1Fu;
    min = 0x80;
  } else if (lead >= 0xE0 && lead <= 0xEF) {
    length = 3;
    codePoint = lead & 0x0Fu;
    min = 0x800;
  } else if (lead >= 0xF0 && lead <= 0xF4) {
    length = 4;
    codePoint = lead & 0x07u;
    min = 0x10000;
  } else {
    return 0;
  }
  if (i + length > text.size()) {
    return 0;
  }
  for (std::size_t k = 1; k < length; ++k) {
    const unsigned c = byte(i + k);
    if ((c & 0xC0u) != 0x80u) {
      return 0;
    }
    codePoint = (codePoint << 6) | (c & 0x3Fu);
  }
  if (codePoint < min || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF)) {
    return 0;
  }
  return length;
}

// Code points that are invisible yet change how a terminal shows the text.
bool isHiddenControl(std::uint32_t cp) {
  return (cp >= 0x80 && cp <= 0x9F)                       // C1 controls, CSI among them
         || cp == 0x061C || cp == 0x200E || cp == 0x200F  // bidi marks
         || (cp >= 0x202A && cp <= 0x202E)                 // bidi embeddings and overrides
         || (cp >= 0x2066 && cp <= 0x2069)                 // bidi isolates
         || cp == 0x2028 || cp == 0x2029;                  // line and paragraph separators
}

void appendHex(std::string& out, const char* format, unsigned value) {
  char buf[12];
  std::snprintf(buf, sizeof buf, format, value);
  out += buf;
}

}  // namespace

std::string printableForTerminal(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c >= 0x20 && c < 0x7F) {
      out += static_cast<char>(c);
      ++i;
      continue;
    }
    if (c < 0x80) {
      switch (c) {
        case '\n':
          out += "\\n";
          break;
        case '\r':
          out += "\\r";
          break;
        case '\t':
          out += "\\t";
          break;
        default:
          appendHex(out, "\\x%02x", c);  // other C0 controls (ESC among them) and DEL
      }
      ++i;
      continue;
    }
    std::uint32_t cp = 0;
    const std::size_t length = decodeUtf8(text, i, cp);
    if (length == 0) {
      appendHex(out, "\\x%02x", c);
      ++i;
    } else if (isHiddenControl(cp)) {
      appendHex(out, "\\u%04x", static_cast<unsigned>(cp));
      i += length;
    } else {
      out.append(text, i, length);
      i += length;
    }
  }
  return out;
}

}  // namespace tandem::host

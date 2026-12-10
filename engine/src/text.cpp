#include "text.hpp"

#include <cstddef>
#include <cstdint>

namespace tandem::detail {

namespace {

// Collapses whitespace while building the display string. It receives ' ' for
// any space, '\n' for a line break, and printable ASCII otherwise.
class Collapser {
 public:
  Collapser(std::string& out, bool keepParagraphs) : out_(out), keepParagraphs_(keepParagraphs) {}

  void put(char c) {
    if (c == ' ') {
      space_ = true;
      return;
    }
    if (c == '\n') {
      ++newlines_;
      return;
    }
    if (!out_.empty()) {
      // Two line breaks with only spaces between them are a blank line.
      if (newlines_ >= 2) {
        out_.push_back(keepParagraphs_ ? '\n' : ' ');
      } else if (newlines_ == 1 || space_) {
        out_.push_back(' ');
      }
    }
    newlines_ = 0;
    space_ = false;
    out_.push_back(c);
  }

  void put(const char* s) {
    for (; *s != '\0'; ++s) {
      put(*s);
    }
  }

 private:
  std::string& out_;
  bool keepParagraphs_;
  int newlines_ = 0;
  bool space_ = false;
};

void putCodePoint(Collapser& c, std::uint32_t cp) {
  switch (cp) {
    case 0x2018:  // left single quotation mark
    case 0x2019:  // right single quotation mark
      c.put('\'');
      return;
    case 0x201C:  // left double quotation mark
    case 0x201D:  // right double quotation mark
      c.put('"');
      return;
    case 0x2013:  // en dash
      c.put('-');
      return;
    case 0x2014:  // em dash
      c.put("--");
      return;
    case 0x2026:  // horizontal ellipsis
      c.put("...");
      return;
    case 0x00A0:  // no-break space
      c.put(' ');
      return;
    default:
      // The font has printable ASCII only.
      c.put('?');
      return;
  }
}

void putAscii(Collapser& c, char ch) {
  if (ch == '\n') {
    c.put('\n');
  } else if (ch == ' ' || ch == '\t' || ch == '\v' || ch == '\f') {
    c.put(' ');
  } else if (ch >= 0x20 && ch <= 0x7E) {
    c.put(ch);
  } else {
    c.put('?');
  }
}

// Decodes UTF-8. An invalid sequence shows its first byte as '?' and decoding
// resumes at the next byte; toml++ rejects invalid UTF-8 anyway, so this only
// keeps the function total.
std::string normalize(std::string_view raw, bool keepParagraphs) {
  std::string out;
  out.reserve(raw.size());
  Collapser c(out, keepParagraphs);
  const std::size_t n = raw.size();
  std::size_t i = 0;
  while (i < n) {
    const auto b = static_cast<unsigned char>(raw[i]);
    if (b < 0x80) {
      if (b == '\r') {
        // CRLF and a lone CR are both one line break.
        if (i + 1 < n && raw[i + 1] == '\n') {
          ++i;
          continue;
        }
        c.put('\n');
      } else {
        putAscii(c, static_cast<char>(b));
      }
      ++i;
      continue;
    }
    std::size_t len = 0;
    std::uint32_t cp = 0;
    std::uint32_t minimum = 0;
    if ((b & 0xE0u) == 0xC0u) {
      len = 2;
      cp = b & 0x1Fu;
      minimum = 0x80;
    } else if ((b & 0xF0u) == 0xE0u) {
      len = 3;
      cp = b & 0x0Fu;
      minimum = 0x800;
    } else if ((b & 0xF8u) == 0xF0u) {
      len = 4;
      cp = b & 0x07u;
      minimum = 0x10000;
    }
    bool ok = len != 0 && i + len <= n;
    for (std::size_t k = 1; ok && k < len; ++k) {
      const auto cont = static_cast<unsigned char>(raw[i + k]);
      if ((cont & 0xC0u) != 0x80u) {
        ok = false;
      }
      cp = (cp << 6) | (cont & 0x3Fu);
    }
    if (ok && (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))) {
      ok = false;
    }
    if (!ok) {
      c.put('?');
      ++i;
      continue;
    }
    putCodePoint(c, cp);
    i += len;
  }
  return out;
}

bool isAsciiSpace(char ch) { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f'; }

}  // namespace

std::string normalizeText(std::string_view raw) { return normalize(raw, true); }

std::string normalizeLine(std::string_view raw) { return normalize(raw, false); }

std::string normalizeAnswer(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  for (char ch : raw) {
    if (isAsciiSpace(ch)) {
      continue;
    }
    if (ch >= 'a' && ch <= 'z') {
      ch = static_cast<char>(ch - 'a' + 'A');
    }
    out.push_back(ch);
  }
  return out;
}

bool isTypeable(std::string_view s) {
  for (char ch : s) {
    if (!isAsciiSpace(ch) && (ch < 0x20 || ch > 0x7E)) {
      return false;
    }
  }
  return true;
}

bool isIdentifier(std::string_view s) {
  if (s.empty() || s[0] < 'a' || s[0] > 'z') {
    return false;
  }
  for (char ch : s) {
    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_';
    if (!ok) {
      return false;
    }
  }
  return true;
}

}  // namespace tandem::detail

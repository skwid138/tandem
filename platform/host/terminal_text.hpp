#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace tandem::host {

// `text` made safe to print on a terminal or put in a window title. Messages
// on stderr are often built from content (role ids, labels, the engine's
// error text quoting a file), and a content file must not be able to move
// the cursor, recolour or clear the terminal, or reorder what is shown.
//
// Escaped, so they stay visible: C0 controls and DEL as \n, \r, \t or \xNN;
// bytes that aren't valid UTF-8 as \xNN; C1 controls (U+0080..U+009F), the
// line and paragraph separators and the bidirectional formatting characters
// as \uNNNN. Printable ASCII and other valid UTF-8 pass through unchanged.
std::string printableForTerminal(std::string_view text);

// Decodes the valid UTF-8 sequence at text[i]. Returns its length, or 0 if
// the bytes there are not valid UTF-8 (bad lead or continuation byte,
// truncation, overlong form, surrogate, or beyond U+10FFFF).
std::size_t decodeUtf8(std::string_view text, std::size_t i, std::uint32_t& codePoint);

// Code points that are invisible yet change how a terminal or a viewer shows
// the text around them: C1 controls (U+0080..U+009F, CSI among them), the
// bidirectional marks, embeddings, overrides and isolates, and the line and
// paragraph separators. Everything that shows content escapes them: stderr
// (printableForTerminal) and the headless runner's JSON.
bool isHiddenControl(std::uint32_t codePoint);

}  // namespace tandem::host

#pragma once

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

}  // namespace tandem::host

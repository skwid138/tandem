#pragma once

// Text rules shared by the loader, the rules and the UI. The single source is
// docs/content-format.md ("Text", "Matching answers", "Identifiers").

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace tandem::detail {

// The display form of a content string: typographic characters become ASCII
// (see the table in the spec), any other non-ASCII character or control
// character becomes '?', a blank line starts a new paragraph, and single line
// breaks and runs of spaces collapse to one space. Paragraphs are separated by
// one '\n' in the result, which has no leading or trailing whitespace.
std::string normalizeText(std::string_view raw);

// normalizeText() for one-line fields (titles, labels, names): paragraph
// breaks become spaces as well.
std::string normalizeLine(std::string_view raw);

// Answer matching: ASCII letters uppercased and all whitespace removed. The
// typographic conversions deliberately do not apply: answers must be
// printable ASCII because the player types them (spec, "Matching answers").
std::string normalizeAnswer(std::string_view raw);

// Finds the first character a player can't type: anything outside printable
// ASCII (0x20..0x7E), so tabs and line breaks too; the only whitespace an
// answer may hold is the ordinary space. Sets `codePoint` (decoded from
// UTF-8) and returns true if there is one.
bool findUntypeable(std::string_view s, std::uint32_t& codePoint);

// "U+00A0": how messages name a character, so an invisible one is visible.
std::string codePointName(std::uint32_t codePoint);

// Characters other than the ordinary space: what max_length limits.
std::size_t nonSpaceLength(std::string_view s);

// [a-z][a-z0-9_]*
bool isIdentifier(std::string_view s);

}  // namespace tandem::detail

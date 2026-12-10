"""Text and identifier rules from docs/content-format.md.

The spec is the single source for these rules; the engine implements the same
table in C++. Keep this module the only place the validator defines them.
"""

from __future__ import annotations

import re

IDENTIFIER_RE = re.compile(r"[a-z][a-z0-9_]*")

# docs/content-format.md, "Text > Characters": converted by the engine, so they are fine in files.
NORMALIZATION: dict[str, str] = {
    chr(0x2018): "'",  # left single quotation mark
    chr(0x2019): "'",  # right single quotation mark
    chr(0x201C): '"',  # left double quotation mark
    chr(0x201D): '"',  # right double quotation mark
    chr(0x2013): "-",  # en dash
    chr(0x2014): "--",  # em dash
    chr(0x2026): "...",  # horizontal ellipsis
    chr(0x00A0): " ",  # non-breaking space
}

# Line breaks and tabs are layout, not glyphs: the engine folds them to spaces or paragraphs.
_LAYOUT_CHARS = frozenset("\n\r\t")

# Typed answers: the engine drops all whitespace and uppercases (spec: "Matching answers").
_WHITESPACE_RE = re.compile(r"\s+")
_NOT_ALNUM_RE = re.compile(r"[^A-Za-z0-9]")


def is_identifier(value: str) -> bool:
    return IDENTIFIER_RE.fullmatch(value) is not None


def normalize_display(text: str) -> str:
    """Apply the engine's typographic conversions (the spec's table)."""
    return "".join(NORMALIZATION.get(ch, ch) for ch in text)


def displayable(ch: str) -> bool:
    """True if the screen font can show `ch` after normalization."""
    return ch in _LAYOUT_CHARS or " " <= ch <= "~"


def undisplayable_chars(text: str) -> list[tuple[str, int]]:
    """Distinct characters the screen cannot show, with their first 1-based line number."""
    seen: dict[str, int] = {}
    for line_no, line in enumerate(text.split("\n"), start=1):
        for ch in normalize_display(line):
            if not displayable(ch) and ch not in seen:
                seen[ch] = line_no
    return list(seen.items())


def displayed(text: str) -> str:
    """The text as shown: conversions applied, whitespace runs folded to one space, trimmed.

    The engine compares labels in this form, so the validator must too.
    """
    return _WHITESPACE_RE.sub(" ", normalize_display(text)).strip()


def displayed_length(text: str) -> int:
    """Length on screen, after conversions and folding."""
    return len(displayed(text))


def normalize_answer(text: str) -> str:
    """The engine's answer comparison form: no whitespace, uppercase."""
    return _WHITESPACE_RE.sub("", text).upper()


def clue_fold(text: str) -> str:
    """The clue check's comparison form: letters and digits only, case-insensitive."""
    return _NOT_ALNUM_RE.sub("", text).lower()


def describe_char(ch: str) -> str:
    """A name an author can recognise: the character and its code point."""
    return f"'{ch}' (U+{ord(ch):04X})" if ch.isprintable() else f"U+{ord(ch):04X}"

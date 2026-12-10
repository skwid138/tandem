"""These tests mirror the tables in docs/content-format.md."""

from __future__ import annotations

import pytest

from tandem_validate import rules

E_ACUTE = chr(0xE9)


@pytest.mark.parametrize(
    ("typed", "shown"),
    [
        (chr(0x2018), "'"),
        (chr(0x2019), "'"),
        (chr(0x201C), '"'),
        (chr(0x201D), '"'),
        (chr(0x2013), "-"),
        (chr(0x2014), "--"),
        (chr(0x2026), "..."),
        (chr(0x00A0), " "),
    ],
)
def test_spec_normalization_table(typed: str, shown: str) -> None:
    assert rules.normalize_display(typed) == shown
    assert rules.undisplayable_chars(typed) == []


def test_normalization_table_is_exactly_the_spec_table() -> None:
    assert len(rules.NORMALIZATION) == 8


@pytest.mark.parametrize("ident", ["a", "reading_room", "x1", "a_b_2"])
def test_valid_identifiers(ident: str) -> None:
    assert rules.is_identifier(ident)


@pytest.mark.parametrize(
    "ident", ["", "Reading", "1a", "_a", "a-b", "a b", "a\n", "caf" + E_ACUTE, "has:x"]
)
def test_invalid_identifiers(ident: str) -> None:
    assert not rules.is_identifier(ident)


def test_other_non_ascii_is_reported_with_first_line() -> None:
    assert rules.undisplayable_chars("ok\nna" + E_ACUTE + "\n" + E_ACUTE) == [(E_ACUTE, 2)]


def test_layout_characters_are_fine() -> None:
    assert rules.undisplayable_chars("a\tb\r\nc") == []


def test_control_character_is_reported() -> None:
    assert rules.undisplayable_chars("a\x07b") == [("\x07", 1)]


def test_displayed_length_uses_converted_text_and_folds_spaces() -> None:
    assert rules.displayed_length("a" + chr(0x2014) + "b") == 4
    assert rules.displayed_length("a   b\n c") == 5


def test_answer_normalization_drops_whitespace_and_uppercases() -> None:
    assert rules.normalize_answer(" f e r n ") == "FERN"
    assert rules.normalize_answer("a-b") == "A-B"


def test_clue_fold_keeps_letters_and_digits_only() -> None:
    assert rules.clue_fold("4, 1, 2, 7") == "4127"
    assert rules.clue_fold("FERN, fern!") == "fernfern"

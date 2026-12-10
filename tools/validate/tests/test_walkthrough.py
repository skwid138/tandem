"""Walkthrough step forms and label handling."""

from __future__ import annotations

from pathlib import Path

import pytest

from .fixtures import findings_for, has

LOCK = 'choose = "Try the lock", answer = "42"'


def wt(old: str, new: str) -> dict[str, tuple[str, str]]:
    return {"walkthrough": (old, new)}


def test_wrong_answer_step_is_accepted(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path,
        **wt(
            "  { " + LOCK + " },",
            '  { choose = "Try the lock", answer = "7", wrong = true },\n  { ' + LOCK + " },",
        ),
    )
    assert findings == []


def test_hidden_step_is_accepted_for_an_existing_label(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path, **wt("  { " + LOCK + " },", '  { hidden = "Leave" },\n  { ' + LOCK + " },")
    )
    assert findings == []


def test_hidden_label_must_exist(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path, **wt("  { " + LOCK + " },", '  { hidden = "Leev" },\n  { ' + LOCK + " },")
    )
    assert has(findings, "error", "walkthrough-label-missing", "roles.alpha.steps[0].hidden")


@pytest.mark.parametrize(
    "step",
    [
        '{ choose = "Leave", hidden = "Leave" }',
        '{ answer = "1" }',
        '{ hidden = "Leave", answer = "1" }',
        '{ hidden = "Leave", wrong = true }',
    ],
)
def test_step_must_have_exactly_one_form(tmp_path: Path, step: str) -> None:
    findings = findings_for(tmp_path, **wt('{ choose = "Leave" }', step))
    assert has(findings, "error", "walkthrough-step-form")


def test_wrong_without_answer_is_rejected(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path, **wt('{ choose = "Leave" }', '{ choose = "Leave", wrong = true }')
    )
    assert has(findings, "error", "walkthrough-step-form", "roles.alpha.steps[1].wrong")


def test_wrong_must_be_boolean(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, **wt('answer = "42" }', 'answer = "42", wrong = "no" }'))
    assert has(findings, "error", "field-type", "roles.alpha.steps[0].wrong")


def test_unknown_step_key_is_an_error(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path, **wt('{ choose = "Leave" }', '{ choose = "Leave", note = "x" }')
    )
    assert has(findings, "error", "unknown-key", "roles.alpha.steps[1].note")


def test_labels_compare_after_normalization(tmp_path: Path) -> None:
    # The file's label has a curly apostrophe; the walkthrough uses a straight one.
    curly = chr(0x2019)
    findings = findings_for(
        tmp_path,
        alpha=('label = "Leave"', f'label = "Don{curly}t leave"'),
        walkthrough=('choose = "Leave"', 'choose = "Don\'t   leave"'),
    )
    assert findings == []


def test_duplicate_labels_compare_after_normalization(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path,
        alpha=('label = "Leave"', f'label = "Try{chr(0xA0)}the lock"'),
    )
    assert has(findings, "warning", "label-duplicate", "scenes.hall.actions[1].label")


def test_answer_must_be_typeable(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, **wt('answer = "42"', 'answer = "4\\u00a02"'))
    assert has(findings, "error", "walkthrough-answer-not-typeable", "roles.alpha.steps[0].answer")


def test_answer_longer_than_max_length_is_an_error_even_if_wrong(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path,
        **wt(
            "{ " + LOCK + " },",
            '{ choose = "Try the lock", answer = "123", wrong = true },\n  { ' + LOCK + " },",
        ),
    )
    assert has(findings, "error", "walkthrough-answer-too-long")


def test_spaces_in_a_walkthrough_answer_do_not_count(tmp_path: Path) -> None:
    assert findings_for(tmp_path, **wt('answer = "42"', 'answer = "4 2"')) == []


def test_end_scene_must_be_an_ending(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, **wt('end_scene = "outside"', 'end_scene = "hall"'))
    assert has(findings, "error", "walkthrough-end-not-ending", "roles.alpha.end_scene")

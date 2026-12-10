"""Fixtures for the first review round's validator fixes."""

from __future__ import annotations

from pathlib import Path

import pytest

from tandem_validate.findings import Finding

from .fixtures import findings_for, has

ITEM_BETA = (
    "[scenes.lab]",
    '[items.note]\nname = "Note"\ndescription = "Scribbled: 4 2."\n\n[scenes.lab]',
)
ITEM_CLUE = ('clue = "beta:lab"', 'clue = "beta:item:note"')


def _sub(base: Path, name: str) -> Path:
    path = base / name
    path.mkdir()
    return path


def errors(findings: list[Finding]) -> list[str]:
    return [f.code for f in findings if f.severity == "error"]


# Answers --------------------------------------------------------------------------------


@pytest.mark.parametrize("bad", ["\\u00a0", "\\t", "\\u00e9"])
def test_answer_only_allows_the_ordinary_space(tmp_path: Path, bad: str) -> None:
    findings = findings_for(tmp_path, alpha=('answers = ["42"]', f'answers = ["4{bad}2"]'))
    (f,) = [f for f in findings if f.code == "answer-not-typeable"]
    assert f.location == "scenes.hall.actions[0].answers[0]"
    assert "U+" in f.message


def test_answer_with_ordinary_spaces_is_fine(tmp_path: Path) -> None:
    assert findings_for(tmp_path, alpha=('answers = ["42"]', 'answers = ["4 2"]')) == []


def test_answer_longer_than_the_input_line_is_an_error(tmp_path: Path) -> None:
    long_answer = " ".join("ab" for _ in range(12))  # 35 characters, 24 non-space
    findings = findings_for(
        tmp_path,
        alpha=('answers = ["42"]\nmax_length = 2', f'answers = ["{long_answer}"]\nmax_length = 32'),
    )
    assert has(findings, "error", "answer-exceeds-max-length", "scenes.hall.actions[0].answers[0]")


# Clues ----------------------------------------------------------------------------------


def test_item_clue_is_found_in_name_or_description(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=ITEM_CLUE, beta=ITEM_BETA)
    assert errors(findings) == []


def test_item_clue_missing_item(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=('clue = "beta:lab"', 'clue = "beta:item:ghost"'))
    assert has(findings, "error", "ref-missing-item", "scenes.hall.actions[0].clue")


def test_item_clue_answer_absent(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path, alpha=ITEM_CLUE, beta=(ITEM_BETA[0], ITEM_BETA[1].replace("4 2", "none"))
    )
    assert has(findings, "error", "clue-answer-not-found", "scenes.hall.actions[0].clue")


def test_scene_text_does_not_satisfy_an_item_clue(tmp_path: Path) -> None:
    # The lab scene says "4, 2" but the item does not: the item form checks only the item.
    findings = findings_for(
        tmp_path, alpha=ITEM_CLUE, beta=(ITEM_BETA[0], ITEM_BETA[1].replace("4 2", "x"))
    )
    assert has(findings, "error", "clue-answer-not-found")


@pytest.mark.parametrize("clue", ["beta:thing:note", "beta:item:note:x", "a:b:c"])
def test_clue_format_rejects_other_shapes(tmp_path: Path, clue: str) -> None:
    findings = findings_for(tmp_path, alpha=('clue = "beta:lab"', f'clue = "{clue}"'))
    assert has(findings, "error", "clue-format")


# Length limits --------------------------------------------------------------------------

LIMITS = [
    ("adventure", 'title = "Demo"', "title", 38, "title"),
    ("adventure", 'name = "Alpha"', "name", 30, "roles[0].name"),
    ("adventure", 'description = "First role."', "description", 160, "roles[0].description"),
    ("alpha", 'prompt = "Enter two digits."', "prompt", 120, "scenes.hall.actions[0].prompt"),
]


@pytest.mark.parametrize(("stem", "old", "key", "limit", "location"), LIMITS)
def test_limit_is_inclusive_and_an_error_beyond(
    tmp_path: Path, stem: str, old: str, key: str, limit: int, location: str
) -> None:
    ok = findings_for(_sub(tmp_path, "ok"), **{stem: (old, f'{key} = "{"x" * limit}"')})
    assert not has(ok, "error", "length-exceeded")
    bad = findings_for(_sub(tmp_path, "bad"), **{stem: (old, f'{key} = "{"x" * (limit + 1)}"')})
    assert has(bad, "error", "length-exceeded", location)


# Feedback -------------------------------------------------------------------------------


def test_action_without_text_or_goto_warns(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=('goto = "outside"', 'set = ["opened"]'))
    assert has(findings, "warning", "action-no-feedback", "scenes.hall.actions[1]")


def test_prompt_without_success_feedback_warns(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=('text = "Click."\n', ""))
    assert has(findings, "warning", "action-no-feedback", "scenes.hall.actions[0]")

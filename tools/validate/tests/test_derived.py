"""`derived_from`: answers the players work out together.

Spec: docs/content-format.md, "Derived answers". The engine's loader tests
(engine/tests/test_loader.cpp, "derived_from references") use the same reference strings:
both sides must accept and reject the same forms and roles.
"""

from __future__ import annotations

from pathlib import Path

import pytest

from tandem_validate.findings import Finding

from .fixtures import findings_for, has

WHERE = "scenes.hall.actions[0]"
# The baseline prompt's answer is 42 and beta's lab shows "4, 2". These edits hide it, so a
# literal clue would fail and only a derived reference can pass.
HIDE_ANSWER = ("A panel reads 4, 2.", "A panel shows two dials.")
ITEM_BETA = (
    "[scenes.lab]",
    '[items.card]\nname = "Card"\ndescription = "Add six."\n\n[scenes.lab]',
)


def derived(refs: str) -> tuple[str, str]:
    return ('clue = "beta:lab"', f"derived_from = {refs}")


def codes(findings: list[Finding]) -> list[tuple[str, str, str]]:
    return [(f.severity, f.code, f.location) for f in findings]


# Accepted --------------------------------------------------------------------------------


@pytest.mark.parametrize(
    "refs",
    [
        '["beta:lab"]',
        '["alpha:hall", "beta:lab"]',  # one place in each role: the usual cooperative case
        '["beta:lab", "beta:done"]',
    ],
)
def test_derived_answer_need_not_appear_anywhere(tmp_path: Path, refs: str) -> None:
    assert findings_for(tmp_path, alpha=derived(refs), beta=HIDE_ANSWER) == []


def test_derived_item_reference(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path, alpha=derived('["alpha:hall", "beta:item:card"]'), beta=ITEM_BETA
    )
    assert [f for f in findings if f.code != "item-never-given"] == []


def test_a_scene_called_item_is_a_scene_reference(tmp_path: Path) -> None:
    beta = ("[scenes.done]", '[scenes.item]\ntitle = "Item"\ntext = "A room."\nending = true\n\n'
            "[scenes.done]")  # fmt: skip
    findings = findings_for(tmp_path, alpha=derived('["beta:item"]'), beta=beta)
    assert not [f for f in findings if f.severity == "error"]


# Rejected: the same forms the engine rejects ---------------------------------------------


@pytest.mark.parametrize(
    "ref",
    [
        "beta",
        "beta/lab",
        "beta:",
        ":lab",
        "beta:item:",
        "beta::lab",
        "beta:thing:card",
        "beta:item:card:x",
        "a:b:c",
        "Beta:lab",
        "beta:Lab",
        "",
    ],
)
def test_malformed_reference(tmp_path: Path, ref: str) -> None:
    findings = findings_for(tmp_path, alpha=derived(f'["alpha:hall", "{ref}"]'))
    assert has(findings, "error", "clue-format", f"{WHERE}.derived_from[1]")


def test_unknown_role(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=derived('["beta:lab", "gamma:lab"]'))
    assert codes(findings) == [("error", "ref-missing-role", f"{WHERE}.derived_from[1]")]


def test_missing_scene(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=derived('["beta:lab", "beta:attic"]'))
    assert codes(findings) == [("error", "ref-missing-scene", f"{WHERE}.derived_from[1]")]


def test_missing_scene_in_the_asking_role(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=derived('["alpha:attic", "beta:lab"]'))
    assert codes(findings) == [("error", "ref-missing-scene", f"{WHERE}.derived_from[0]")]


def test_missing_item(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=derived('["beta:lab", "beta:item:ghost"]'))
    assert codes(findings) == [("error", "ref-missing-item", f"{WHERE}.derived_from[1]")]


def test_every_entry_is_checked_not_just_the_first(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=derived('["beta:lab", "beta:done", "beta:attic"]'))
    assert codes(findings) == [("error", "ref-missing-scene", f"{WHERE}.derived_from[2]")]


@pytest.mark.parametrize(
    ("refs", "code", "location"),
    [
        ("[]", "field-empty", f"{WHERE}.derived_from"),
        ('"beta:lab"', "field-type", f"{WHERE}.derived_from"),
        ("[1]", "field-type", f"{WHERE}.derived_from[0]"),
    ],
)
def test_derived_from_is_a_non_empty_list_of_text(
    tmp_path: Path, refs: str, code: str, location: str
) -> None:
    assert has(findings_for(tmp_path, alpha=derived(refs)), "error", code, location)


def test_clue_and_derived_from_together_is_an_error(tmp_path: Path) -> None:
    both = ('clue = "beta:lab"', 'clue = "beta:lab"\nderived_from = ["beta:done"]')
    findings = findings_for(tmp_path, alpha=both)
    assert codes(findings) == [("error", "clue-conflict", f"{WHERE}.derived_from")]


def test_typo_in_the_key_is_an_unknown_key_with_a_hint(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=('clue = "beta:lab"', 'derived-from = ["beta:lab"]'))
    (f,) = [f for f in findings if f.code == "unknown-key"]
    assert f.location == f"{WHERE}.derived-from"
    assert "derived_from" in f.message


# Warnings --------------------------------------------------------------------------------


def test_only_the_asking_role_warns(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=derived('["alpha:hall", "alpha:outside"]'))
    assert codes(findings) == [("warning", "clue-same-role", f"{WHERE}.derived_from")]


def test_derived_from_without_a_prompt_warns(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path, alpha=('goto = "outside"', 'goto = "outside"\nderived_from = ["beta:lab"]')
    )
    assert codes(findings) == [
        ("warning", "prompt-field-without-prompt", "scenes.hall.actions[1].derived_from")
    ]


# What the messages promise ---------------------------------------------------------------


def test_messages_do_not_claim_to_check_the_deduction(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=derived('["alpha:hall", "beta:attic"]'))
    (f,) = findings
    assert "only that" in f.message and "playtest" in f.message


def test_literal_clue_failure_points_to_derived_from(tmp_path: Path) -> None:
    (f,) = findings_for(tmp_path, beta=HIDE_ANSWER)
    assert f.code == "clue-answer-not-found"
    assert "derived_from" in f.message

"""One defect per case: the validator must name it with the right code and location."""

from __future__ import annotations

from pathlib import Path

import pytest

from tandem_validate.validator import validate

from .fixtures import build, findings_for, has

Edit = tuple[str, str]

CASES: list[tuple[str, dict[str, Edit], str, str, str]] = [
    # (id, edits, severity, code, location)
    ("format-missing", {"adventure": ("format = 1\n", "")}, "error", "format-missing", "format"),
    (
        "format-unsupported",
        {"adventure": ("format = 1", "format = 2")},
        "error",
        "format-unsupported",
        "format",
    ),
    ("title-missing", {"adventure": ('title = "Demo"\n', "")}, "error", "field-missing", "title"),
    (
        "title-wrong-type",
        {"adventure": ('title = "Demo"', "title = 5")},
        "error",
        "field-type",
        "title",
    ),
    (
        "adventure-id-bad",
        {"adventure": ('id = "demo"', 'id = "Demo"')},
        "error",
        "id-invalid",
        "id",
    ),
    (
        "text-speed-negative",
        {"adventure": ("title = ", "text_speed = -1\ntitle = ")},
        "error",
        "value-out-of-range",
        "text_speed",
    ),
    (
        "unknown-key-typo",
        {"alpha": ('show_if = ["opened"]', 'show-if = ["opened"]')},
        "warning",
        "unknown-key",
        "scenes.hall.details[0].show-if",
    ),
    (
        "unknown-role-key",
        {"adventure": ('name = "Alpha"', 'name = "Alpha"\ncolour = "red"')},
        "warning",
        "unknown-key",
        "roles[0].colour",
    ),
    (
        "role-id-bad",
        {"adventure": ('id = "alpha"', 'id = "Alpha"')},
        "error",
        "id-invalid",
        "roles[0].id",
    ),
    (
        "role-duplicate",
        {"adventure": ('id = "beta"', 'id = "alpha"')},
        "error",
        "role-duplicate",
        "roles[1].id",
    ),
    (
        "role-file-in-folder",
        {"adventure": ('file = "alpha.toml"', 'file = "sub/alpha.toml"')},
        "error",
        "role-file-path",
        "roles[0].file",
    ),
    (
        "role-file-missing",
        {"adventure": ('file = "alpha.toml"', 'file = "nope.toml"')},
        "error",
        "role-file-missing",
        "roles[0].file",
    ),
    (
        "start-missing-scene",
        {"adventure": ('start = "hall"', 'start = "hal"')},
        "error",
        "ref-missing-scene",
        "roles[0].start",
    ),
    (
        "goto-missing-scene",
        {"alpha": ('goto = "outside"', 'goto = "outsid"')},
        "error",
        "ref-missing-scene",
        "scenes.hall.actions[1].goto",
    ),
    (
        "goto-bad-identifier",
        {"alpha": ('goto = "outside"', 'goto = "Outside"')},
        "error",
        "id-invalid",
        "scenes.hall.actions[1].goto",
    ),
    (
        "scene-id-bad",
        {"alpha": ("[scenes.outside]", "[scenes.Outside]")},
        "error",
        "id-invalid",
        "scenes.Outside",
    ),
    (
        "item-id-bad",
        {"alpha": ("[items.key]", "[items.Key]")},
        "error",
        "id-invalid",
        "items.Key",
    ),
    (
        "give-missing-item",
        {"alpha": ('give = ["key"]', 'give = ["kee"]')},
        "error",
        "ref-missing-item",
        "scenes.hall.actions[0].give[0]",
    ),
    (
        "take-missing-item",
        {"alpha": ('give = ["key"]', 'give = ["key"]\ntake = ["ghost"]')},
        "error",
        "ref-missing-item",
        "scenes.hall.actions[0].take[0]",
    ),
    (
        "has-missing-item",
        {"alpha": ("has:key", "has:ghost")},
        "error",
        "ref-missing-item",
        "scenes.hall.actions[1].show_if[0]",
    ),
    (
        "condition-with-space",
        {"alpha": ('"!opened"', '"not opened"')},
        "error",
        "condition-invalid",
        "scenes.hall.actions[0].show_if[0]",
    ),
    (
        "condition-or",
        {"alpha": ('"!opened"', '"a or b"')},
        "error",
        "condition-invalid",
        "scenes.hall.actions[0].show_if[0]",
    ),
    (
        "condition-double-negation",
        {"alpha": ('"!opened"', '"!!opened"')},
        "error",
        "condition-invalid",
        "scenes.hall.actions[0].show_if[0]",
    ),
    (
        "condition-not-a-list",
        {"alpha": ('show_if = ["!opened"]', 'show_if = "!opened"')},
        "error",
        "field-type",
        "scenes.hall.actions[0].show_if",
    ),
    (
        "flag-set-bad-identifier",
        {"alpha": ('set = ["opened"]', 'set = ["Opened"]')},
        "error",
        "id-invalid",
        "scenes.hall.actions[0].set[0]",
    ),
    (
        "flag-read-never-set",
        {"alpha": ('set = ["opened"]\n', "")},
        "error",
        "flag-never-set",
        "scenes.hall.details[0].show_if[0]",
    ),
    (
        "flag-set-never-read",
        {"alpha": ('set = ["opened"]', 'set = ["opened", "extra"]')},
        "warning",
        "flag-never-used",
        "scenes.hall.actions[0].set[1]",
    ),
    (
        "flag-cleared-never-set",
        {"alpha": ('set = ["opened"]', 'set = ["opened"]\nclear = ["ghost"]')},
        "warning",
        "flag-never-set",
        "scenes.hall.actions[0].clear[0]",
    ),
    (
        "item-never-given",
        {"alpha": ('give = ["key"]\n', "")},
        "warning",
        "item-never-given",
        "items.key",
    ),
    (
        "item-name-too-long",
        {"alpha": ('name = "Small key"', f'name = "{"k" * 31}"')},
        "error",
        "length-exceeded",
        "items.key.name",
    ),
    (
        "scene-title-too-long",
        {"alpha": ('title = "Hall"', f'title = "{"t" * 39}"')},
        "error",
        "length-exceeded",
        "scenes.hall.title",
    ),
    (
        "label-too-long",
        {"alpha": ('label = "Leave"', f'label = "{"l" * 37}"')},
        "error",
        "length-exceeded",
        "scenes.hall.actions[1].label",
    ),
    (
        "label-duplicate",
        {"alpha": ('label = "Leave"', 'label = "Try the lock"')},
        "warning",
        "label-duplicate",
        "scenes.hall.actions[1].label",
    ),
    (
        "required-scene-text-missing",
        {"alpha": ('text = "Fresh air."\n', "")},
        "error",
        "field-missing",
        "scenes.outside.text",
    ),
    (
        "ending-wrong-type",
        {"alpha": ("ending = true", 'ending = "yes"')},
        "error",
        "field-type",
        "scenes.outside.ending",
    ),
    (
        "ending-with-actions",
        {
            "alpha": (
                "ending = true",
                'ending = true\n[[scenes.outside.actions]]\nlabel = "Back"\ngoto = "hall"',
            )
        },
        "error",
        "ending-has-actions",
        "scenes.outside.actions",
    ),
    (
        "dead-end-scene",
        {"alpha": ("ending = true", "ending = false")},
        "warning",
        "scene-dead-end",
        "scenes.outside",
    ),
    (
        "no-reachable-ending",
        {"alpha": ("ending = true", "ending = false")},
        "error",
        "role-no-reachable-ending",
        "scenes",
    ),
    (
        "image-reserved",
        {"alpha": ('title = "Hall"', 'title = "Hall"\nimage = "images/hall.bmp"')},
        "warning",
        "image-not-supported",
        "scenes.hall.image",
    ),
    (
        "prompt-without-answers",
        {"alpha": ('answers = ["42"]\n', "")},
        "error",
        "prompt-answers-missing",
        "scenes.hall.actions[0].answers",
    ),
    (
        "prompt-empty-answers",
        {"alpha": ('answers = ["42"]', "answers = []")},
        "error",
        "prompt-answers-missing",
        "scenes.hall.actions[0].answers",
    ),
    (
        "answers-without-prompt",
        {"alpha": ('prompt = "Enter two digits."\n', "")},
        "error",
        "answers-without-prompt",
        "scenes.hall.actions[0].answers",
    ),
    (
        "max-length-without-prompt",
        {"alpha": ('prompt = "Enter two digits."\n', "")},
        "warning",
        "prompt-field-without-prompt",
        "scenes.hall.actions[0].max_length",
    ),
    (
        "answer-too-long-for-default-limit",
        {"alpha": ('answers = ["42"]\nmax_length = 2', f'answers = ["{"9" * 25}"]')},
        "error",
        "answer-exceeds-max-length",
        "scenes.hall.actions[0].answers[0]",
    ),
    (
        "answer-exceeds-explicit-max-length",
        {"alpha": ('answers = ["42"]', 'answers = ["421"]')},
        "error",
        "answer-exceeds-max-length",
        "scenes.hall.actions[0].answers[0]",
    ),
    (
        "max-length-too-big",
        {"alpha": ("max_length = 2", "max_length = 33")},
        "error",
        "value-out-of-range",
        "scenes.hall.actions[0].max_length",
    ),
    (
        "max-length-zero",
        {"alpha": ("max_length = 2", "max_length = 0")},
        "error",
        "value-out-of-range",
        "scenes.hall.actions[0].max_length",
    ),
    (
        "answer-blank",
        {"alpha": ('answers = ["42"]', 'answers = ["  "]')},
        "error",
        "answer-empty",
        "scenes.hall.actions[0].answers[0]",
    ),
    (
        "answer-non-ascii",
        {"alpha": ('answers = ["42"]', 'answers = ["caf\\u00e9"]')},
        "error",
        "answer-not-typeable",
        "scenes.hall.actions[0].answers[0]",
    ),
    (
        "clue-bad-format",
        {"alpha": ('clue = "beta:lab"', 'clue = "beta/lab"')},
        "error",
        "clue-format",
        "scenes.hall.actions[0].clue",
    ),
    (
        "clue-missing-role",
        {"alpha": ('clue = "beta:lab"', 'clue = "gamma:lab"')},
        "error",
        "ref-missing-role",
        "scenes.hall.actions[0].clue",
    ),
    (
        "clue-missing-scene",
        {"alpha": ('clue = "beta:lab"', 'clue = "beta:attic"')},
        "error",
        "ref-missing-scene",
        "scenes.hall.actions[0].clue",
    ),
    (
        "clue-answer-absent",
        {"beta": ("4, 2.", "4, 3.")},
        "error",
        "clue-answer-not-found",
        "scenes.hall.actions[0].clue",
    ),
    (
        "clue-same-role",
        {"alpha": ('clue = "beta:lab"', 'clue = "alpha:outside"')},
        "warning",
        "clue-same-role",
        "scenes.hall.actions[0].clue",
    ),
    (
        "non-ascii-text",
        {"beta": ("All finished.", "All fin\\u00efshed.")},
        "warning",
        "char-not-displayable",
        "scenes.done.text",
    ),
    (
        "walkthrough-unknown-role",
        {"walkthrough": ("[roles.beta]", "[roles.gamma]")},
        "error",
        "ref-missing-role",
        "roles.gamma",
    ),
    (
        "walkthrough-role-missing",
        {
            "walkthrough": (
                '[roles.beta]\nsteps = [\n  { choose = "Press the button" },\n]\n'
                'end_scene = "done"\n',
                "",
            )
        },
        "warning",
        "walkthrough-role-missing",
        "roles",
    ),
    (
        "walkthrough-label-missing",
        {"walkthrough": ('choose = "Leave"', 'choose = "Depart"')},
        "error",
        "walkthrough-label-missing",
        "roles.alpha.steps[1].choose",
    ),
    (
        "walkthrough-answer-on-plain-action",
        {"walkthrough": ('choose = "Leave"', 'choose = "Leave", answer = "x"')},
        "error",
        "walkthrough-answer-unexpected",
        "roles.alpha.steps[1].answer",
    ),
    (
        "walkthrough-prompt-without-answer",
        {
            "walkthrough": (
                '{ choose = "Try the lock", answer = "42" }',
                '{ choose = "Try the lock" }',
            )
        },
        "error",
        "walkthrough-answer-missing",
        "roles.alpha.steps[0]",
    ),
    (
        "walkthrough-answer-too-long",
        {"walkthrough": ('answer = "42"', 'answer = "4242"')},
        "warning",
        "walkthrough-answer-too-long",
        "roles.alpha.steps[0].answer",
    ),
    (
        "walkthrough-end-scene-missing",
        {"walkthrough": ('end_scene = "outside"', 'end_scene = "outsid"')},
        "error",
        "ref-missing-scene",
        "roles.alpha.end_scene",
    ),
    (
        "walkthrough-end-scene-required",
        {"walkthrough": ('end_scene = "outside"\n', "")},
        "error",
        "field-missing",
        "roles.alpha.end_scene",
    ),
    (
        "walkthrough-end-not-an-ending",
        {"walkthrough": ('end_scene = "outside"', 'end_scene = "hall"')},
        "warning",
        "walkthrough-end-not-ending",
        "roles.alpha.end_scene",
    ),
    (
        "walkthrough-flag-never-set",
        {"walkthrough": ('flags = ["opened"]', 'flags = ["ghost"]')},
        "error",
        "flag-never-set",
        "roles.alpha.flags[0]",
    ),
    (
        "walkthrough-item-undeclared",
        {"walkthrough": ('items = ["key"]', 'items = ["ghost"]')},
        "error",
        "ref-missing-item",
        "roles.alpha.items[0]",
    ),
    (
        "walkthrough-unknown-key",
        {"walkthrough": ('end_scene = "outside"', 'end_scene = "outside"\nend-scene = "x"')},
        "warning",
        "unknown-key",
        "roles.alpha.end-scene",
    ),
    (
        "walkthrough-step-typo",
        {"walkthrough": ('{ choose = "Leave" }', '{ chose = "Leave" }')},
        "error",
        "field-missing",
        "roles.alpha.steps[1].choose",
    ),
]


@pytest.mark.parametrize(
    ("edits", "severity", "code", "location"),
    [pytest.param(c[1], c[2], c[3], c[4], id=c[0]) for c in CASES],
)
def test_defect_is_reported(
    tmp_path: Path, edits: dict[str, Edit], severity: str, code: str, location: str
) -> None:
    findings = findings_for(tmp_path, **edits)
    assert has(findings, severity, code, location), [f.as_dict() for f in findings]
    assert all(f.message and f.file for f in findings)


def test_whitespace_in_answer_does_not_count_toward_max_length(tmp_path: Path) -> None:
    assert findings_for(tmp_path, alpha=('answers = ["42"]', 'answers = [" 4 2 "]')) == []


def test_unlisted_toml_file_is_warned(tmp_path: Path) -> None:
    build(tmp_path)
    (tmp_path / "extra.toml").write_text("x = 1\n", encoding="utf-8")
    findings = validate(tmp_path)
    assert has(findings, "warning", "file-unlisted")
    assert [f.file for f in findings] == ["extra.toml"]

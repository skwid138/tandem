"""Things that look suspicious but are valid, and exact boundaries."""

from __future__ import annotations

from pathlib import Path

from tandem_validate.validator import validate

from .fixtures import build, findings_for, has


def _sub(base: Path, name: str) -> Path:
    path = base / name
    path.mkdir()
    return path


def test_limits_are_inclusive(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path,
        alpha=('title = "Hall"', f'title = "{"t" * 38}"'),
        beta=('label = "Press the button"', f'label = "{"l" * 36}"'),
        walkthrough=('choose = "Press the button"', f'choose = "{"l" * 36}"'),
    )
    assert findings == []


def test_typographic_characters_are_converted_not_reported(tmp_path: Path) -> None:
    text = " ".join(chr(c) for c in (0x2018, 0x2019, 0x201C, 0x201D, 0x2013, 0x2014, 0x2026, 0xA0))
    assert findings_for(tmp_path, beta=("All finished.", text)) == []


def test_length_limit_counts_converted_characters(tmp_path: Path) -> None:
    # 37 letters plus an em dash that the engine shows as two characters: 39 > 38.
    title = "t" * 37 + chr(0x2014)
    findings = findings_for(tmp_path, alpha=('title = "Hall"', f'title = "{title}"'))
    assert has(findings, "error", "length-exceeded", "scenes.hall.title")


def test_clue_check_ignores_case_spacing_and_punctuation(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, beta=("4, 2.", "Four? No: 4 - 3 (three)"))
    assert has(findings, "error", "clue-answer-not-found")  # "Four" is not the digit 4
    assert findings_for(tmp_path, beta=("4, 2.", "x4-2y")) == []


def test_clue_matches_details_and_action_text(tmp_path: Path) -> None:
    detail = (
        'text = "A panel reads 4, 2."\n',
        'text = "A panel."\n\n[[scenes.lab.details]]\ntext = "Scratched: 42"\n',
    )
    assert findings_for(_sub(tmp_path, "detail"), beta=detail) == []
    action = (
        'text = "A panel reads 4, 2."\n',
        'text = "A panel."\n',
    )
    # Move the digits into the action's result text instead.
    root = build(_sub(tmp_path, "action"), beta=action)
    beta = (root / "beta.toml").read_text(encoding="utf-8")
    (root / "beta.toml").write_text(
        beta.replace('goto = "done"', 'text = "A tag says 42."\ngoto = "done"'), encoding="utf-8"
    )
    assert validate(root) == []


def test_clue_needs_only_one_accepted_answer_to_appear(tmp_path: Path) -> None:
    assert findings_for(tmp_path, alpha=('answers = ["42"]', 'answers = ["42", "ZZ"]')) == []


def test_clue_is_not_checked_on_a_prompt_without_valid_answers(tmp_path: Path) -> None:
    # The prompt's own error is enough; no answer can be looked for. (Found by the clue
    # mutation check, engine/tests/clue_mutation_check.py.)
    findings = findings_for(tmp_path, alpha=('answers = ["42"]', "answers = []"))
    assert [f.code for f in findings] == ["prompt-answers-missing"]


def test_answer_without_letters_or_digits_is_never_found(tmp_path: Path) -> None:
    # The check compares letters and digits only, so "?!" folds to nothing and can't be shown.
    findings = findings_for(
        tmp_path,
        alpha=('answers = ["42"]', 'answers = ["?!"]'),
        beta=("A panel reads 4, 2.", "A panel reads ?!"),
    )
    assert [f.code for f in findings] == ["clue-answer-not-found"]


def test_clue_is_optional(tmp_path: Path) -> None:
    assert findings_for(tmp_path, alpha=('clue = "beta:lab"\n', "")) == []


def test_walkthrough_is_optional(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "walkthrough.toml").unlink()
    assert validate(root) == []


def test_non_prompt_and_prompt_share_label_is_not_flagged(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path, walkthrough=('choose = "Leave"', 'choose = "Try the lock", answer = "42"')
    )
    assert findings == []


def test_unreachable_scene_warns(tmp_path: Path) -> None:
    extra = '\n[scenes.attic]\ntitle = "Attic"\ntext = "Dusty."\nending = true\n'
    root = build(tmp_path)
    with (root / "alpha.toml").open("a", encoding="utf-8") as fh:
        fh.write(extra)
    findings = validate(root)
    assert has(findings, "warning", "scene-unreachable", "scenes.attic")
    assert not has(findings, "error", "role-no-reachable-ending")


def test_reachability_ignores_conditions(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=('show_if = ["has:key"]', 'show_if = ["opened"]'))
    assert not has(findings, "warning", "scene-unreachable")
    assert not has(findings, "error", "role-no-reachable-ending")

from __future__ import annotations

import shutil
from pathlib import Path

from tandem_validate.validator import validate

from .fixtures import build

EXAMPLE = Path(__file__).resolve().parents[3] / "content" / "example"


def test_example_adventure_is_clean() -> None:
    assert validate(EXAMPLE) == []


def test_example_clues_are_still_checked_literally(tmp_path: Path) -> None:
    # Compatibility: derived_from changed nothing for existing content. Take the tray numbers
    # out of the greenhouse and the example's literal clue fails as before.
    root = tmp_path / "content" / "example"  # where the id 'example' belongs
    shutil.copytree(EXAMPLE, root)
    gardener = root / "gardener.toml"
    text = gardener.read_text(encoding="utf-8")
    assert text.count("4, 1, 2, 7") == 1
    gardener.write_text(text.replace("4, 1, 2, 7", "four numbers"), encoding="utf-8")
    findings = validate(root)
    assert [(f.file, f.code, f.location) for f in findings] == [
        ("archivist.toml", "clue-answer-not-found", "scenes.reading_room.actions[0].clue")
    ]


def test_baseline_fixture_is_clean(tmp_path: Path) -> None:
    assert validate(build(tmp_path)) == []

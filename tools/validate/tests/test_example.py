from __future__ import annotations

from pathlib import Path

from tandem_validate.validator import validate

from .fixtures import build

EXAMPLE = Path(__file__).resolve().parents[3] / "content" / "example"


def test_example_adventure_is_clean() -> None:
    assert validate(EXAMPLE) == []


def test_baseline_fixture_is_clean(tmp_path: Path) -> None:
    assert validate(build(tmp_path)) == []

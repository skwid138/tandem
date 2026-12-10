"""Count budgets and the TOML 1.0 pin."""

from __future__ import annotations

import tomllib
from pathlib import Path

import pytest

from tandem_validate.toml_io import count_items
from tandem_validate.validator import validate

from .fixtures import build, has


def test_count_definition() -> None:
    # root table 1; a=1 key+value 2; t table: key+table 2, its x=1 key+value 2;
    # arr: key 1, elements 3; tables in an array: 2 x (table 1 + key+value 2)
    doc = tomllib.loads("a = 1\n[t]\nx = 1\n[[l]]\nn = 1\n[[l]]\nn = 2\n")
    assert count_items(doc) == 1 + 2 + (1 + 1 + 2) + (1 + 2 * (1 + 2))
    assert count_items({"arr": [1, 2, 3]}) == 1 + 1 + 3


@pytest.mark.parametrize(
    ("name", "limit"), [("adventure.toml", 512), ("alpha.toml", 1536), ("walkthrough.toml", 8192)]
)
def test_count_budget_boundary(tmp_path: Path, name: str, limit: int) -> None:
    for sub, extra in (("ok", 0), ("over", 1)):
        root = tmp_path / sub
        root.mkdir()
        build(root)
        path = root / name
        base = count_items(tomllib.loads(path.read_text(encoding="utf-8")))
        # One key plus (need - 1) array elements adds exactly `need` items.
        need = limit - base + extra
        filler = "\nfiller = [" + ", ".join(["1"] * (need - 1)) + "]\n" if need > 0 else ""
        path.write_text(path.read_text(encoding="utf-8") + filler, encoding="utf-8")
        findings = validate(root)
        assert has(findings, "error", "toml-too-many-values") is bool(extra), (name, sub)


def test_example_is_far_below_the_budgets() -> None:
    from .test_example import EXAMPLE

    for name, limit in (("adventure", 512), ("archivist", 1536), ("walkthrough", 8192)):
        text = (EXAMPLE / f"{name}.toml").read_text(encoding="utf-8")
        assert count_items(tomllib.loads(text)) < limit / 4


def test_tomllib_reads_toml_1_0_only() -> None:
    """Python 3.15 added TOML 1.1 to tomllib; the spec says 1.0, so pyproject pins below it."""
    with pytest.raises(tomllib.TOMLDecodeError):
        tomllib.loads("a = {b = 1,\n c = 2,\n}")
    with pytest.raises(tomllib.TOMLDecodeError):
        tomllib.loads('a = "\\e"')

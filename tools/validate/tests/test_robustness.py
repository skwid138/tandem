"""Size limits, hostile input, file-name rule and the example id."""

from __future__ import annotations

import shutil
from pathlib import Path

import pytest

from tandem_validate.validator import validate

from .fixtures import build, findings_for, has
from .test_example import EXAMPLE


def pad(root: Path, name: str, size: int) -> None:
    path = root / name
    text = path.read_text(encoding="utf-8")
    path.write_text(text + "\n#" + "x" * (size - len(text) - 2), encoding="utf-8")


@pytest.mark.parametrize(
    ("name", "limit"),
    [("adventure.toml", 8192), ("alpha.toml", 24576), ("walkthrough.toml", 65536)],
)
def test_file_size_limit(tmp_path: Path, name: str, limit: int) -> None:
    root = build(_mk(tmp_path, "ok"))
    pad(root, name, limit)
    assert not has(validate(root), "error", "file-too-large")
    over = build(_mk(tmp_path, "over"))
    pad(over, name, limit + 1)
    findings = validate(over)
    assert has(findings, "error", "file-too-large")
    assert [f.file for f in findings if f.code == "file-too-large"] == [name]


def _mk(base: Path, name: str) -> Path:
    path = base / name
    path.mkdir()
    return path


def test_deeply_nested_toml_is_a_finding_not_a_traceback(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "beta.toml").write_text("x = " + "[" * 5000 + "]" * 5000 + "\n", encoding="utf-8")
    assert has(validate(root), "error", "toml-too-deep")


def test_deep_nesting_in_a_known_key_is_a_type_error(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=('answers = ["42"]', 'answers = [[[[["42"]]]]]'))
    assert has(findings, "error", "field-type")


@pytest.mark.parametrize("name", ["a/b.toml", "a\\b.toml", "c:d.toml", ".hidden.toml", "..", "."])
def test_role_file_name_rule(tmp_path: Path, name: str) -> None:
    escaped = name.replace("\\", "\\\\")
    findings = findings_for(tmp_path, adventure=('file = "alpha.toml"', f'file = "{escaped}"'))
    assert has(findings, "error", "role-file-path", "roles[0].file")


def test_role_file_name_too_long_is_a_finding(tmp_path: Path) -> None:
    long_name = "a" * 300 + ".toml"
    findings = findings_for(tmp_path, adventure=('file = "alpha.toml"', f'file = "{long_name}"'))
    assert has(findings, "error", "role-file-path", "roles[0].file")


def test_example_id_elsewhere_warns(tmp_path: Path) -> None:
    root = _mk(tmp_path, "copy")
    for f in EXAMPLE.glob("*.toml"):
        shutil.copy(f, root / f.name)
    findings = validate(root)
    assert [(f.severity, f.code) for f in findings] == [("warning", "adventure-id-example")]


def test_example_id_in_the_repo_example_is_fine() -> None:
    assert validate(EXAMPLE) == []


def test_example_id_in_content_example_elsewhere_is_fine(tmp_path: Path) -> None:
    root = tmp_path / "content" / "example"
    root.mkdir(parents=True)
    for f in EXAMPLE.glob("*.toml"):
        shutil.copy(f, root / f.name)
    assert validate(root) == []

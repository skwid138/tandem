"""File-level problems: syntax, encoding, missing files."""

from __future__ import annotations

from pathlib import Path

import pytest

from tandem_validate.validator import validate

from .fixtures import build, has


def test_toml_syntax_error_reports_file_line_and_column(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "alpha.toml").write_text('[scenes.hall]\ntitle = "Hall\ntext = "x"\n', encoding="utf-8")
    findings = [f for f in validate(root) if f.code == "toml-syntax"]
    assert len(findings) == 1
    f = findings[0]
    assert (f.file, f.severity) == ("alpha.toml", "error")
    assert f.line == 2
    assert f.column is not None and f.column >= 1
    assert "line 2" in f.message


def test_toml_syntax_error_at_end_of_document(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "beta.toml").write_text('[scenes.lab]\ntitle = """open\n', encoding="utf-8")
    (f,) = [f for f in validate(root) if f.code == "toml-syntax"]
    assert f.line == 3 and f.column == 1


def test_missing_adventure_file(tmp_path: Path) -> None:
    findings = validate(tmp_path)
    assert has(findings, "error", "file-missing")
    assert findings[0].file == "adventure.toml"


def test_invalid_utf8(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "beta.toml").write_bytes(b'[scenes.lab]\ntitle = "\xff"\n')
    assert has(validate(root), "error", "file-encoding")


def test_adventure_without_roles(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "adventure.toml").write_text(
        'format = 1\nid = "demo"\ntitle = "Demo"\n', encoding="utf-8"
    )
    assert has(validate(root), "error", "field-missing", "roles")


def test_role_file_without_scenes(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "beta.toml").write_text("", encoding="utf-8")
    findings = validate(root)
    assert has(findings, "error", "field-missing", "scenes")
    assert has(findings, "error", "ref-missing-scene", "roles[1].start")


@pytest.mark.parametrize("value", ["true", "1.0", '"1"'])
def test_format_must_be_an_integer(tmp_path: Path, value: str) -> None:
    root = build(tmp_path)
    text = (root / "adventure.toml").read_text(encoding="utf-8")
    (root / "adventure.toml").write_text(text.replace("format = 1", f"format = {value}"))
    assert has(validate(root), "error", "field-type", "format")


def test_unknown_key_is_an_error_with_suggestion(tmp_path: Path) -> None:
    root = build(tmp_path, alpha=('show_if = ["!opened"]', 'show-if = ["!opened"]'))
    findings = validate(root)
    (f,) = [f for f in findings if f.code == "unknown-key"]
    assert f.severity == "error" and "show_if" in f.message


def test_image_key_stays_a_warning(tmp_path: Path) -> None:
    root = build(tmp_path, alpha=('title = "Hall"', 'title = "Hall"\nimage = "images/a.bmp"'))
    findings = validate(root)
    assert has(findings, "warning", "image-not-supported")
    assert not has(findings, "error", "unknown-key")


def test_unparseable_role_file_does_not_cascade(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "beta.toml").write_text('[scenes.lab]\ntitle = "a\\q"\n', encoding="utf-8")
    findings = validate(root)
    assert [f.code for f in findings if f.severity == "error"] == ["toml-syntax"]
    assert not has(findings, "error", "ref-missing-role")
    assert not has(findings, "warning", "file-unlisted")


def test_missing_role_file_does_not_cascade(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "beta.toml").unlink()
    findings = validate(root)
    assert [f.code for f in findings if f.severity == "error"] == ["role-file-missing"]
    assert not has(findings, "warning", "file-unlisted")

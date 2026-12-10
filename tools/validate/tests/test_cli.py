"""The command line contract."""

from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

from tandem_validate.cli import main

from .fixtures import build
from .test_example import EXAMPLE


def run_module(*args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, "-m", "tandem_validate", *args],
        capture_output=True,
        text=True,
        check=False,
    )


def test_help_goes_to_stdout_and_exits_zero() -> None:
    result = run_module("--help")
    assert result.returncode == 0
    assert "usage: tandem-validate" in result.stdout
    assert "exit codes" in result.stdout
    assert result.stderr == ""


def test_valid_adventure_json(capsys: pytest.CaptureFixture[str]) -> None:
    assert main([str(EXAMPLE)]) == 0
    doc = json.loads(capsys.readouterr().out)
    assert doc["version"] == 1
    assert doc["adventure"] == str(EXAMPLE)
    assert doc["valid"] is True
    assert doc["errors"] == [] and doc["warnings"] == []
    assert doc["summary"] == {"errors": 0, "warnings": 0}


def test_warnings_only_still_exits_zero(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    build(tmp_path)
    (tmp_path / "extra.toml").write_text("x = 1\n", encoding="utf-8")
    assert main([str(tmp_path)]) == 0
    doc = json.loads(capsys.readouterr().out)
    assert doc["valid"] is True
    assert [w["code"] for w in doc["warnings"]] == ["file-unlisted"]


def test_invalid_adventure_exits_one_with_finding_shape(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    build(tmp_path, alpha=('give = ["key"]', 'give = ["kee"]'))
    assert main([str(tmp_path)]) == 1
    doc = json.loads(capsys.readouterr().out)
    assert doc["valid"] is False
    (finding,) = doc["errors"]
    assert set(finding) == {
        "severity",
        "code",
        "file",
        "location",
        "where",
        "line",
        "column",
        "message",
    }
    assert finding["severity"] == "error"
    assert finding["code"] == "ref-missing-item"
    assert finding["file"] == "alpha.toml"
    assert finding["location"] == "scenes.hall.actions[0].give[0]"


def test_syntax_error_json_has_line_and_column(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    build(tmp_path)
    (tmp_path / "beta.toml").write_text("[scenes.lab\n", encoding="utf-8")
    assert main([str(tmp_path)]) == 1
    doc = json.loads(capsys.readouterr().out)
    syntax = next(e for e in doc["errors"] if e["code"] == "toml-syntax")
    assert syntax["file"] == "beta.toml"
    assert isinstance(syntax["line"], int) and isinstance(syntax["column"], int)


def test_text_format_groups_by_file(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    build(tmp_path, alpha=('give = ["key"]', 'give = ["kee"]'))
    assert main([str(tmp_path), "--format", "text"]) == 1
    out = capsys.readouterr().out
    lines = out.splitlines()
    assert "alpha.toml" in lines
    assert any(
        "ref-missing-item" in line and 'scene hall, action 1 ("Try the lock"), give entry 1' in line
        for line in lines
    )
    assert "INVALID: 1 error(s)," in out
    assert "not playtesting" in out
    with pytest.raises(json.JSONDecodeError):
        json.loads(out)


def test_text_format_valid(capsys: pytest.CaptureFixture[str]) -> None:
    assert main([str(EXAMPLE), "--format", "text"]) == 0
    assert "VALID: 0 error(s), 0 warning(s)." in capsys.readouterr().out


def test_usage_error_exits_two_on_stderr() -> None:
    result = run_module()
    assert result.returncode == 2
    assert result.stdout == ""
    assert "usage:" in result.stderr


def test_bad_format_option_exits_two() -> None:
    result = run_module(str(EXAMPLE), "--format", "xml")
    assert result.returncode == 2


def test_missing_directory_is_io_failure(tmp_path: Path) -> None:
    result = run_module(str(tmp_path / "nope"))
    assert result.returncode == 5
    assert result.stdout == ""
    assert "not a directory" in result.stderr


@pytest.mark.skipif(os.geteuid() == 0, reason="root can read everything")
def test_unreadable_file_is_io_failure(tmp_path: Path) -> None:
    build(tmp_path)
    target = tmp_path / "beta.toml"
    target.chmod(0)
    try:
        result = run_module(str(tmp_path))
    finally:
        target.chmod(0o644)
    assert result.returncode == 5
    assert "beta.toml" in result.stderr
    assert result.stdout == ""

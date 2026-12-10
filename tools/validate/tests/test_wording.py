"""Human-readable locations and terminal safety of the text report."""

from __future__ import annotations

import json
from pathlib import Path

import pytest

from tandem_validate.cli import main
from tandem_validate.findings import Finding

from .fixtures import build, findings_for


def where_of(findings: list[Finding], code: str) -> str:
    return next(f.where for f in findings if f.code == code)


def test_action_location_is_one_based_with_label(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=('goto = "outside"', 'goto = "outsid"'))
    assert where_of(findings, "ref-missing-scene") == 'scene hall, action 2 ("Leave"), goto'


def test_detail_item_and_walkthrough_locations(tmp_path: Path) -> None:
    findings = findings_for(
        tmp_path,
        alpha=('show_if = ["opened"]', 'show_if = ["opened", "BAD"]'),
        walkthrough=('{ choose = "Leave" }', '{ choose = "Depart" }'),
    )
    assert where_of(findings, "condition-invalid") == "scene hall, detail 1, show_if entry 2"
    assert where_of(findings, "walkthrough-label-missing") == "role alpha, step 2, choose"
    sub = tmp_path / "x"
    sub.mkdir()
    findings = findings_for(
        sub,
        alpha=('name = "Small key"', f'name = "{"k" * 31}"'),
    )
    assert where_of(findings, "length-exceeded") == "item key, name"


def test_json_keeps_machine_path_and_adds_where(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    build(tmp_path, alpha=('goto = "outside"', 'goto = "outsid"'))
    main([str(tmp_path)])
    errors = json.loads(capsys.readouterr().out)["errors"]
    err = next(e for e in errors if e["code"] == "ref-missing-scene")
    assert err["location"] == "scenes.hall.actions[1].goto"
    assert err["where"] == 'scene hall, action 2 ("Leave"), goto'


def test_text_report_escapes_control_characters(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    build(tmp_path, alpha=("[scenes.outside]", '[scenes.outside]\n"a\\u001b[31mb" = 1'))
    main([str(tmp_path), "--format", "text"])
    out = capsys.readouterr().out
    assert "\x1b" not in out
    assert "\\x1b" in out
    assert out.isprintable() or all(c.isprintable() or c == "\n" for c in out)

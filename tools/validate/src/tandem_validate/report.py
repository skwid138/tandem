"""Rendering findings as JSON or text."""

from __future__ import annotations

import json
from itertools import groupby

from .findings import ERROR, WARNING, Finding

OUTPUT_VERSION = 1


def counts(findings: list[Finding]) -> tuple[int, int]:
    errors = sum(1 for f in findings if f.severity == ERROR)
    return errors, sum(1 for f in findings if f.severity == WARNING)


def render_json(adventure: str, findings: list[Finding]) -> str:
    errors = [f.as_dict() for f in findings if f.severity == ERROR]
    warnings = [f.as_dict() for f in findings if f.severity == WARNING]
    doc = {
        "version": OUTPUT_VERSION,
        "adventure": adventure,
        "valid": not errors,
        "summary": {"errors": len(errors), "warnings": len(warnings)},
        "errors": errors,
        "warnings": warnings,
    }
    return json.dumps(doc, indent=2) + "\n"


def safe(text: str) -> str:
    """Escape control and other non-printable characters so content cannot drive the terminal."""
    return "".join(
        ch
        if ch.isprintable()
        else (f"\\x{ord(ch):02x}" if ord(ch) < 0x100 else f"\\u{ord(ch):04x}")
        for ch in text
    )


def render_text(adventure: str, findings: list[Finding]) -> str:
    lines = [f"Adventure: {safe(adventure)}", ""]
    for file, group in groupby(findings, key=lambda f: f.file):
        lines.append(safe(file))
        for f in group:
            where = f"line {f.line}, column {f.column}" if f.line is not None else f.where
            prefix = f"  {f.severity.upper():7} {f.code}"
            lines.append(safe(f"{prefix}  {where}") if where else prefix)
            lines.append(safe(f"          {f.message}"))
        lines.append("")
    errors, warnings = counts(findings)
    verdict = "VALID" if errors == 0 else "INVALID"
    lines.append(f"{verdict}: {errors} error(s), {warnings} warning(s).")
    lines.append("Structural checks only; this is not playtesting.")
    return "\n".join(lines) + "\n"

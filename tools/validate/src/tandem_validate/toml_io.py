"""Reading TOML files, turning parse failures into findings."""

from __future__ import annotations

import re
import tomllib
from pathlib import Path
from typing import Any

from .findings import Sink

_POSITION_RE = re.compile(r"\(at line (\d+), column (\d+)\)")
_MESSAGE_RE = re.compile(r"\s*\(at (?:line \d+, column \d+|end of document)\)\s*$")


def load_toml(path: Path, name: str, sink: Sink) -> dict[str, Any] | None:
    """Parse `path`. Content problems become findings; I/O problems raise OSError."""
    if not path.is_file():
        sink.error(name, "file-missing", "", f"The file {name} does not exist.")
        return None
    raw = path.read_bytes()
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError as exc:
        sink.error(
            name,
            "file-encoding",
            "",
            f"{name} is not valid UTF-8 text (problem at byte {exc.start}). "
            "Save the file as UTF-8.",
        )
        return None
    try:
        return tomllib.loads(text)
    except tomllib.TOMLDecodeError as exc:
        line, column = _position(str(exc), text)
        reason = _MESSAGE_RE.sub("", str(exc))
        sink.error(
            name,
            "toml-syntax",
            "",
            f"TOML syntax error at line {line}, column {column}: {reason}. "
            "Check quotes, brackets and the = signs near that spot.",
            line,
            column,
        )
        return None


def _position(message: str, text: str) -> tuple[int, int]:
    match = _POSITION_RE.search(message)
    if match:
        return int(match.group(1)), int(match.group(2))
    lines = text.split("\n")
    return len(lines), len(lines[-1]) + 1

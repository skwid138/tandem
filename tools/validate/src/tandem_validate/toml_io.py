"""Reading TOML files, turning parse failures into findings."""

from __future__ import annotations

import errno
import os
import re
import stat
import tomllib
from pathlib import Path
from typing import Any

from .findings import Sink

_POSITION_RE = re.compile(r"\(at line (\d+), column (\d+)\)")
_MESSAGE_RE = re.compile(r"\s*\(at (?:line \d+, column \d+|end of document)\)\s*$")
# The engine's storage opens every path component inside the content root with O_NOFOLLOW
# (platform/host/host_storage.cpp), so it can't read a file that is a symbolic link. The
# validator refuses such a file too rather than pass an adventure the engine can't load, and
# opens files without following links, so a link swapped in after the check is an I/O error.
# O_NONBLOCK keeps a FIFO swapped in from hanging the open; it is then refused as not regular.
_OPEN_FLAGS = os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0)


def present(path: Path) -> bool:
    """True if something is at `path`: a file, or a symbolic link even if it leads nowhere."""
    return path.is_symlink() or path.exists()


def load_toml(
    path: Path, name: str, sink: Sink, max_bytes: int, max_count: int
) -> dict[str, Any] | None:
    """Parse `path`. Content problems become findings; I/O problems raise OSError."""
    if path.is_symlink():
        sink.error(
            name,
            "file-symlink",
            "",
            f"{name} is a symbolic link. The engine never follows links inside an adventure, "
            "so it could not read this file. Put the file itself here instead of a link.",
        )
        return None
    if not path.is_file():
        sink.error(name, "file-missing", "", f"The file {name} does not exist.")
        return None
    raw, size = _read_prefix(path, max_bytes + 1)
    if len(raw) > max_bytes:
        sink.error(
            name,
            "file-too-large",
            "",
            f"{name} is {max(size, len(raw))} bytes but the limit is {max_bytes}. The device "
            "has little memory for parsing. Split the content or shorten it.",
        )
        return None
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
        data = tomllib.loads(text)
    except RecursionError:
        sink.error(
            name,
            "toml-too-deep",
            "",
            f"{name} is nested too deeply (arrays or inline tables inside each other). "
            "The format allows at most 4 levels.",
        )
        return None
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
    count = count_items(data)
    if count > max_count:
        sink.error(
            name,
            "toml-too-many-values",
            "",
            f"{name} has {count} keys, tables and values but the limit is {max_count}. The "
            "device has little memory for parsing. Split the content or shorten it.",
        )
        return None
    return data


def _read_prefix(path: Path, limit: int) -> tuple[bytes, int]:
    """At most `limit` bytes from the start of `path`, and its size, without following a link.

    Reading one byte past the size limit is enough to refuse a file, so a huge one costs no
    memory.
    """
    fd = os.open(path, _OPEN_FLAGS)
    try:
        info = os.fstat(fd)
        if not stat.S_ISREG(info.st_mode):
            raise OSError(errno.EINVAL, "not a regular file", str(path))
        chunks: list[bytes] = []
        remaining = limit
        while remaining > 0:
            chunk = os.read(fd, remaining)
            if not chunk:
                break
            chunks.append(chunk)
            remaining -= len(chunk)
        return b"".join(chunks), info.st_size
    finally:
        os.close(fd)


def _position(message: str, text: str) -> tuple[int, int]:
    match = _POSITION_RE.search(message)
    if match:
        return int(match.group(1)), int(match.group(2))
    lines = text.split("\n")
    return len(lines), len(lines[-1]) + 1


def count_items(node: object) -> int:
    """Keys, tables and values in a parsed document, as the README defines them.

    Every key counts 1, every table (including each array-of-tables entry) counts 1 and every
    scalar value (including array elements) counts 1. An array itself is not counted, so this
    never exceeds the engine's own count.
    """
    if isinstance(node, dict):
        return 1 + sum(1 + count_items(v) for v in node.values())
    if isinstance(node, list):
        return sum(count_items(v) for v in node)
    return 1

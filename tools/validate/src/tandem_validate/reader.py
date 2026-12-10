"""Typed access to parsed TOML tables, reporting mistakes as findings."""

from __future__ import annotations

import difflib
from collections.abc import Iterable
from dataclasses import dataclass
from typing import Any

from . import rules
from .findings import Sink


def join(location: str, key: str | int) -> str:
    if isinstance(key, int):
        return f"{location}[{key}]"
    return f"{location}.{key}" if location else key


def _kind(value: object) -> str:
    if isinstance(value, bool):
        return "true/false"
    if isinstance(value, str):
        return "text"
    if isinstance(value, int | float):
        return "a number"
    if isinstance(value, list):
        return "a list"
    if isinstance(value, dict):
        return "a table"
    return type(value).__name__


@dataclass(frozen=True)
class Condition:
    raw: str
    negated: bool
    kind: str  # "flag" or "item"
    name: str


class Reader:
    """Reads fields of one file, so every finding names the file and location."""

    def __init__(self, sink: Sink, file: str) -> None:
        self.sink = sink
        self.file = file

    def error(self, code: str, location: str, message: str) -> None:
        self.sink.error(self.file, code, location, message)

    def warn(self, code: str, location: str, message: str) -> None:
        self.sink.warn(self.file, code, location, message)

    # Unknown keys -------------------------------------------------------------------------

    def check_keys(self, table: dict[str, Any], allowed: Iterable[str], location: str) -> None:
        allowed_set = set(allowed)
        for key in table:
            if key in allowed_set:
                continue
            where = join(location, key)
            guess = self._suggest(key, allowed_set)
            hint = f" Did you mean '{guess}'?" if guess else ""
            # An error, not a warning: a typo such as show-if would silently drop a condition
            # (and so a lock). The engine rejects unknown keys too.
            self.error(
                "unknown-key",
                where,
                f"'{key}' is not a known setting here, and a misspelt setting is silently "
                f"lost.{hint}",
            )

    @staticmethod
    def _suggest(key: str, allowed: set[str]) -> str | None:
        folded = key.lower().replace("-", "_")
        if folded in allowed:
            return folded
        close = difflib.get_close_matches(folded, sorted(allowed), n=1, cutoff=0.7)
        return close[0] if close else None

    # Tables and lists ---------------------------------------------------------------------

    def table(self, parent: dict[str, Any], key: str, location: str, *, required: bool) -> Any:
        """A sub-table, or None. Reports wrong types and (if required) absence."""
        where = join(location, key)
        if key not in parent:
            if required:
                self.error("field-missing", where, f"'{key}' is required but missing.")
            return None
        value = parent[key]
        if not isinstance(value, dict):
            self.error("field-type", where, f"'{key}' must be a table, not {_kind(value)}.")
            return None
        return value

    def table_list(
        self, parent: dict[str, Any], key: str, location: str, *, required: bool
    ) -> list[tuple[int, dict[str, Any]]]:
        where = join(location, key)
        if key not in parent:
            if required:
                self.error("field-missing", where, f"'{key}' is required but missing.")
            return []
        value = parent[key]
        if not isinstance(value, list) or not all(isinstance(v, dict) for v in value):
            self.error(
                "field-type",
                where,
                f"'{key}' must be a list of tables written as [[{where.split('[')[0]}]].",
            )
            return []
        return list(enumerate(value))

    # Scalars ------------------------------------------------------------------------------

    def string(
        self,
        table: dict[str, Any],
        key: str,
        location: str,
        *,
        required: bool = False,
        max_len: int | None = None,
        displayed: bool = True,
    ) -> str | None:
        where = join(location, key)
        if key not in table:
            if required:
                self.error("field-missing", where, f"'{key}' is required but missing.")
            return None
        value = table[key]
        if not isinstance(value, str):
            self.error("field-type", where, f"'{key}' must be text, not {_kind(value)}.")
            return None
        if required and not value.strip():
            self.error("field-empty", where, f"'{key}' is empty. Write some text there.")
        if displayed:
            self.check_text(value, where)
        if max_len is not None:
            shown = rules.displayed_length(value)
            if shown > max_len:
                self.error(
                    "length-exceeded",
                    where,
                    f"'{key}' is {shown} characters long but the limit is {max_len}. "
                    "Shorten it so it fits on one screen line.",
                )
        return value

    def check_text(self, value: str, where: str) -> None:
        for ch, line in rules.undisplayable_chars(value):
            self.warn(
                "char-not-displayable",
                where,
                f"The character {rules.describe_char(ch)} (first on line {line} of this text) "
                "cannot be shown on the screen and will appear as '?'. Replace it with plain "
                "ASCII.",
            )

    def boolean(
        self, table: dict[str, Any], key: str, location: str, *, default: bool = False
    ) -> bool:
        if key not in table:
            return default
        value = table[key]
        if not isinstance(value, bool):
            self.error(
                "field-type",
                join(location, key),
                f"'{key}' must be true or false (no quotes), not {_kind(value)}.",
            )
            return default
        return value

    def integer(
        self,
        table: dict[str, Any],
        key: str,
        location: str,
        *,
        minimum: int,
        maximum: int | None = None,
    ) -> int | None:
        if key not in table:
            return None
        where = join(location, key)
        value = table[key]
        if isinstance(value, bool) or not isinstance(value, int):
            self.error("field-type", where, f"'{key}' must be a whole number, not {_kind(value)}.")
            return None
        if value < minimum or (maximum is not None and value > maximum):
            bound = f"at least {minimum}" if maximum is None else f"between {minimum} and {maximum}"
            self.error("value-out-of-range", where, f"'{key}' must be {bound}, but is {value}.")
            return None
        return value

    def identifier(self, value: str, where: str, what: str) -> bool:
        if rules.is_identifier(value):
            return True
        self.error(
            "id-invalid",
            where,
            f"{what} '{value}' is not a valid identifier. Use lowercase letters, digits and "
            "underscores, starting with a letter (for example 'reading_room').",
        )
        return False

    def string_list(
        self, table: dict[str, Any], key: str, location: str, *, required: bool = False
    ) -> list[str]:
        where = join(location, key)
        if key not in table:
            if required:
                self.error("field-missing", where, f"'{key}' is required but missing.")
            return []
        value = table[key]
        if not isinstance(value, list):
            self.error("field-type", where, f'\'{key}\' must be a list like ["a", "b"].')
            return []
        out: list[str] = []
        for i, item in enumerate(value):
            if isinstance(item, str):
                out.append(item)
            else:
                self.error(
                    "field-type",
                    join(where, i),
                    f"Entries of '{key}' must be text in quotes, not {_kind(item)}.",
                )
        return out

    def id_list(
        self, table: dict[str, Any], key: str, location: str, what: str
    ) -> list[tuple[int, str]]:
        """A list of identifiers (flags or items); invalid entries are reported and dropped."""
        where = join(location, key)
        out: list[tuple[int, str]] = []
        for i, item in enumerate(self.string_list(table, key, location)):
            if self.identifier(item, join(where, i), what):
                out.append((i, item))
        return out

    def conditions(self, table: dict[str, Any], location: str) -> list[tuple[int, Condition]]:
        where = join(location, "show_if")
        out: list[tuple[int, Condition]] = []
        for i, raw in enumerate(self.string_list(table, "show_if", location)):
            cond = self._condition(raw, join(where, i))
            if cond is not None:
                out.append((i, cond))
        return out

    def _condition(self, raw: str, where: str) -> Condition | None:
        negated = raw.startswith("!")
        body = raw[1:] if negated else raw
        kind, name = "flag", body
        if body.startswith("has:"):
            kind, name = "item", body[len("has:") :]
        if not rules.is_identifier(name):
            self.error(
                "condition-invalid",
                where,
                f"'{raw}' is not a valid condition. Use a flag name ('read_note'), "
                "'!flag_name', 'has:item_id' or '!has:item_id'. There is no 'or', "
                "no numbers and no spaces.",
            )
            return None
        return Condition(raw, negated, kind, name)

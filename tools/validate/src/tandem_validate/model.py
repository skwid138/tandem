"""Parsed adventure content, after local (single-file) validation."""

from __future__ import annotations

from dataclasses import dataclass, field

from . import rules
from .reader import Condition

# A parsed `clue` or `derived_from` entry: (role id, "scene" or "item", scene or item id).
Reference = tuple[str, str, str]


@dataclass
class Detail:
    location: str
    conditions: list[tuple[int, Condition]]
    text: str


@dataclass
class Action:
    location: str
    label: str
    conditions: list[tuple[int, Condition]]
    text: str
    is_prompt: bool
    answers: list[str]
    max_length: int
    clue: str | None
    goto: str | None
    set_flags: list[tuple[int, str]]
    clear_flags: list[tuple[int, str]]
    take: list[tuple[int, str]]
    give: list[tuple[int, str]]
    # The well-formed `derived_from` references, parsed, with their index in the list; a repeat
    # is listed once.
    derived_from: list[tuple[int, Reference]]
    # False when some `derived_from` entry was not a well-formed reference (already reported).
    derived_from_well_formed: bool


@dataclass
class Scene:
    id: str
    location: str
    ending: bool
    text: str
    details: list[Detail]
    actions: list[Action]
    actions_declared: bool

    def clue_texts(self) -> list[str]:
        """Every string of the scene that a player can read (the clue check's haystack)."""
        return [
            self.text,
            *(d.text for d in self.details),
            *(a.text for a in self.actions),
        ]


@dataclass
class Role:
    id: str
    name: str
    file: str
    start: str
    start_location: str
    scenes: dict[str, Scene] = field(default_factory=dict)
    items: dict[str, str] = field(default_factory=dict)  # item id -> location
    # False when the role is listed but its file is missing or unparseable: the role is still
    # known, but checks that need its contents are skipped.
    loaded: bool = True
    item_texts: dict[str, list[str]] = field(default_factory=dict)


def parse_clue(clue: str) -> Reference | None:
    """Split a reference into (role, kind, id) with kind "scene" or "item"; None if malformed.

    `clue` and each `derived_from` entry share this form.
    """
    parts = clue.split(":")
    if len(parts) == 2:
        role, kind, target = parts[0], "scene", parts[1]
    elif len(parts) == 3 and parts[1] == "item":
        role, kind, target = parts[0], "item", parts[2]
    else:
        return None
    if not rules.is_identifier(role) or not rules.is_identifier(target):
        return None
    return role, kind, target

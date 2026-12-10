"""Human wording for locations: 1-based numbers and labels, like the engine's messages."""

from __future__ import annotations

import re
from dataclasses import replace

from .findings import Finding
from .model import Role

_INDEX_RE = re.compile(r"(\w+)\[(\d+)\]")
_SCENE_RE = re.compile(r"^scenes\.(\w+)(?:\.(actions|details)\[(\d+)\])?(?:\.(.+))?$")
_ITEM_SINGULAR = {"answers": "answer", "details": "detail", "actions": "action", "steps": "step"}


def humanize(findings: list[Finding], roles: dict[str, Role]) -> list[Finding]:
    by_file = {r.file: r for r in roles.values()}
    return [replace(f, where=_where(f, by_file.get(f.file))) for f in findings]


def _numbered(path: str) -> str:
    """`show_if[0]` becomes `show_if entry 1`; list names read as singular nouns."""

    def one(m: re.Match[str]) -> str:
        name = m.group(1)
        noun = _ITEM_SINGULAR.get(name)
        return f"{noun} {int(m.group(2)) + 1}" if noun else f"{name} entry {int(m.group(2)) + 1}"

    return _INDEX_RE.sub(one, path).replace(".", ", ") if "[" in path else path


def _where(f: Finding, role: Role | None) -> str:
    loc = f.location
    if not loc or f.line is not None:
        return loc
    scene = _SCENE_RE.match(loc)
    if scene:
        scene_id, kind, index, rest = scene.groups()
        parts = [f"scene {scene_id}"]
        if kind and index is not None:
            n = int(index)
            label = _label(role, scene_id, kind, n)
            parts.append(f"{kind[:-1]} {n + 1}" + (f' ("{label}")' if label else ""))
        if rest:
            parts.append(_numbered(rest))
        return ", ".join(parts)
    if loc.startswith("items."):
        head, _, rest = loc[len("items.") :].partition(".")
        return ", ".join([f"item {head}", *([rest] if rest else [])])
    walk = re.match(r"^roles\.(\w+)\.(.+)$", loc)
    if walk and f.file == "walkthrough.toml":
        return f"role {walk.group(1)}, " + _numbered(walk.group(2))
    return _numbered(loc)


def _label(role: Role | None, scene_id: str, kind: str, index: int) -> str:
    if role is None or kind != "actions":
        return ""
    scene = role.scenes.get(scene_id)
    if scene is None or index >= len(scene.actions):
        return ""
    return scene.actions[index].label

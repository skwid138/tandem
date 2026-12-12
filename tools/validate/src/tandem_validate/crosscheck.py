"""Checks that need the whole adventure: references, flags, reachability and clues."""

from __future__ import annotations

from collections import deque

from . import rules
from .findings import Sink
from .model import Action, Reference, Role, parse_clue
from .reader import join
from .role_file import DERIVED_NOTE


def check_roles(roles: dict[str, Role], sink: Sink) -> None:
    for role in roles.values():
        if not role.loaded:
            continue
        _check_start(role, sink)
        _check_references(role, roles, sink)
        _check_flags(role, sink)
        _check_items(role, sink)
        _check_reachability(role, sink)
    for role in roles.values():
        if not role.loaded:
            continue
        _check_clues(role, roles, sink)


def _check_start(role: Role, sink: Sink) -> None:
    if role.start and role.start not in role.scenes:
        sink.error(
            "adventure.toml",
            "ref-missing-scene",
            role.start_location,
            f"The start scene '{role.start}' of role '{role.id}' does not exist in "
            f"{role.file}. Check the spelling against the [scenes.*] names there.",
        )


def _check_references(role: Role, roles: dict[str, Role], sink: Sink) -> None:
    f = role.file
    for scene in role.scenes.values():
        for detail in scene.details:
            for i, cond in detail.conditions:
                _check_item_cond(
                    role, cond.kind, cond.name, join(join(detail.location, "show_if"), i), sink
                )
        for action in scene.actions:
            for i, cond in action.conditions:
                _check_item_cond(
                    role, cond.kind, cond.name, join(join(action.location, "show_if"), i), sink
                )
            if (
                action.goto is not None
                and rules.is_identifier(action.goto)
                and action.goto not in role.scenes
            ):
                sink.error(
                    f,
                    "ref-missing-scene",
                    join(action.location, "goto"),
                    f"goto '{action.goto}' does not match any scene in {f}. "
                    f"(Scenes can only lead to scenes of the same role.)",
                )
            for key, entries in (("take", action.take), ("give", action.give)):
                for i, item in entries:
                    if item not in role.items:
                        sink.error(
                            f,
                            "ref-missing-item",
                            join(join(action.location, key), i),
                            f"The item '{item}' is not declared. Add [items.{item}] with a name "
                            "and description, or fix the spelling.",
                        )


def _check_item_cond(role: Role, kind: str, name: str, where: str, sink: Sink) -> None:
    if kind == "item" and name not in role.items:
        sink.error(
            role.file,
            "ref-missing-item",
            where,
            f"The condition refers to item '{name}', which is not declared. Add "
            f"[items.{name}] or fix the spelling.",
        )


def _check_flags(role: Role, sink: Sink) -> None:
    """Flags are scoped to a role. A flag that is read must be set; a set flag should be read."""
    set_at: dict[str, str] = {}
    read_at: dict[str, str] = {}
    cleared_at: dict[str, str] = {}
    for scene in role.scenes.values():
        for detail in scene.details:
            for i, cond in detail.conditions:
                if cond.kind == "flag":
                    read_at.setdefault(cond.name, join(join(detail.location, "show_if"), i))
        for action in scene.actions:
            for i, cond in action.conditions:
                if cond.kind == "flag":
                    read_at.setdefault(cond.name, join(join(action.location, "show_if"), i))
            for i, flag in action.set_flags:
                set_at.setdefault(flag, join(join(action.location, "set"), i))
            for i, flag in action.clear_flags:
                cleared_at.setdefault(flag, join(join(action.location, "clear"), i))

    for flag, where in read_at.items():
        if flag not in set_at:
            sink.error(
                role.file,
                "flag-never-set",
                where,
                f"The flag '{flag}' is used in a condition but no action ever sets it, so this "
                f"condition can never come true (or '!{flag}' is always true). Check the "
                "spelling, or add set = [...] to an action.",
            )
    for flag, where in set_at.items():
        if flag not in read_at and flag not in cleared_at:
            sink.warn(
                role.file,
                "flag-never-used",
                where,
                f"The flag '{flag}' is set but never used in any condition, so it changes "
                "nothing. Remove it or use it in a show_if.",
            )
    for flag, where in cleared_at.items():
        if flag not in set_at:
            sink.warn(
                role.file,
                "flag-never-set",
                where,
                f"The flag '{flag}' is cleared but no action ever sets it.",
            )


def _check_items(role: Role, sink: Sink) -> None:
    given = {item for s in role.scenes.values() for a in s.actions for _, item in a.give}
    for item, where in role.items.items():
        if item not in given:
            sink.warn(
                role.file,
                "item-never-given",
                where,
                f"The item '{item}' is declared but no action gives it to the player.",
            )


def _check_reachability(role: Role, sink: Sink) -> None:
    """Reachability ignores conditions, so it over-approximates what a player can reach."""
    if role.start not in role.scenes:
        return
    seen = {role.start}
    queue = deque([role.start])
    while queue:
        scene = role.scenes[queue.popleft()]
        for action in scene.actions:
            target = action.goto
            if target is not None and target in role.scenes and target not in seen:
                seen.add(target)
                queue.append(target)
    for scene_id, scene in role.scenes.items():
        if scene_id not in seen:
            sink.warn(
                role.file,
                "scene-unreachable",
                scene.location,
                f"Scene '{scene_id}' can never be reached from the start scene "
                f"'{role.start}' by following goto links (conditions are ignored).",
            )
    if not any(role.scenes[s].ending for s in seen):
        sink.error(
            role.file,
            "role-no-reachable-ending",
            "scenes",
            f"Role '{role.id}' has no ending that can be reached from '{role.start}'. "
            "Mark a scene with ending = true and make sure a goto leads there.",
        )


def _check_clues(role: Role, roles: dict[str, Role], sink: Sink) -> None:
    for scene in role.scenes.values():
        for action in scene.actions:
            if action.clue is not None and action.answers:
                _check_literal_clue(role, roles, action, action.clue, sink)
            if action.derived_from:
                _check_derived_from(role, roles, action, sink)


def _check_literal_clue(
    role: Role, roles: dict[str, Role], action: Action, clue: str, sink: Sink
) -> None:
    """`clue`: the place must exist and show one of the accepted answers."""
    parsed = parse_clue(clue)
    if parsed is None:
        return  # clue-format was already reported
    where = join(action.location, "clue")
    found = _resolve(role, roles, parsed, where, "The clue", "", sink)
    if found is None:
        return
    target_role, texts, place, hint = found
    if target_role.id == role.id:
        sink.warn(
            role.file,
            "clue-same-role",
            where,
            "The clue points into the same role. A clue should be found by the other player.",
        )
    haystack = rules.clue_fold(" ".join(texts))
    needles = [rules.clue_fold(a) for a in action.answers]
    if not any(n and n in haystack for n in needles):
        sink.error(
            role.file,
            "clue-answer-not-found",
            where,
            f"None of the answers appears in {place} of role '{target_role.id}' "
            f"({target_role.file}). Checked with letters and digits only, ignoring case. "
            f"Either put the answer in {hint}, or fix the clue. If the players work the answer "
            "out (arithmetic, a cipher, combining what both of them see) rather than read it, "
            "list the places in derived_from instead of clue.",
        )


def _check_derived_from(role: Role, roles: dict[str, Role], action: Action, sink: Sink) -> None:
    """`derived_from`: each place must exist. The answer is not looked for, and the human
    deduction cannot be checked, so nothing here claims to."""
    key_where = join(action.location, "derived_from")
    note = f" {DERIVED_NOTE}"
    for i, ref in action.derived_from:
        _resolve(role, roles, ref, join(key_where, i), "derived_from", note, sink)
    # The caller passes a non-empty list, so all() is never vacuously true here. A misspelt
    # entry was meant as a place too, perhaps the other player's, so it already has its error.
    if action.derived_from_well_formed and all(ref[0] == role.id for _, ref in action.derived_from):
        sink.warn(
            role.file,
            "clue-same-role",
            key_where,
            "Every place in derived_from is in this player's own role, so the answer needs "
            f"nothing from the other player. Add the place the other player reads.{note}",
        )


def _resolve(
    role: Role, roles: dict[str, Role], ref: Reference, where: str, what: str, note: str, sink: Sink
) -> tuple[Role, list[str], str, str] | None:
    """The referenced role, the texts a player can read there, the place and a hint for
    messages; None (with the error reported) if the place does not exist."""
    role_id, kind, target_id = ref
    target_role = roles.get(role_id)
    if target_role is None:
        sink.error(
            role.file,
            "ref-missing-role",
            where,
            f"{what} names role '{role_id}', which is not listed in adventure.toml.{note}",
        )
        return None
    if not target_role.loaded:
        return None  # its file problem is reported on its own
    if kind == "scene":
        scene_target = target_role.scenes.get(target_id)
        if scene_target is None:
            sink.error(
                role.file,
                "ref-missing-scene",
                where,
                f"{what} names scene '{target_id}', which does not exist in "
                f"{target_role.file}.{note}",
            )
            return None
        return (
            target_role,
            scene_target.clue_texts(),
            f"scene '{target_id}'",
            "that scene's text, details or action texts",
        )
    item_texts = target_role.item_texts.get(target_id)
    if item_texts is None:
        sink.error(
            role.file,
            "ref-missing-item",
            where,
            f"{what} names item '{target_id}', which is not declared in {target_role.file}.{note}",
        )
        return None
    return target_role, item_texts, f"item '{target_id}'", "that item's name or description"

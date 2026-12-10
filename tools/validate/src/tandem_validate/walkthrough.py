"""Static checks of walkthrough.toml.

The validator cannot play the game: it does not know which actions are visible at each
step. It checks the walkthrough's structure, that every named label, scene, flag and item
exists, and that `answer` is used only for prompt actions. The engine's walkthrough runner
checks that the steps really work.
"""

from __future__ import annotations

from typing import Any

from . import rules
from .findings import Sink
from .model import Action, Role
from .reader import Reader, join

_TOP_KEYS = ("roles",)
_ROLE_KEYS = ("steps", "end_scene", "flags", "items")
_STEP_KEYS = ("choose", "answer")


def check_walkthrough(data: dict[str, Any], roles: dict[str, Role], sink: Sink) -> None:
    reader = Reader(sink, "walkthrough.toml")
    reader.check_keys(data, _TOP_KEYS, "")
    table = reader.table(data, "roles", "", required=True)
    entries: dict[str, Any] = table or {}
    for role_id, entry in entries.items():
        where = join("roles", role_id)
        role = roles.get(role_id)
        if role is None:
            reader.error(
                "ref-missing-role",
                where,
                f"The walkthrough has a section for role '{role_id}', which is not listed in "
                "adventure.toml.",
            )
            continue
        if not role.loaded:
            continue
        if not isinstance(entry, dict):
            reader.error("field-type", where, f"'{role_id}' must be a table [roles.{role_id}].")
            continue
        _check_role(role, entry, where, reader)
    for role_id in roles:
        if role_id not in entries and table is not None:
            reader.warn(
                "walkthrough-role-missing",
                "roles",
                f"The walkthrough has no section for role '{role_id}', so that role's "
                "solution is not tested.",
            )


def _check_role(role: Role, entry: dict[str, Any], where: str, reader: Reader) -> None:
    reader.check_keys(entry, _ROLE_KEYS, where)
    actions = [a for s in role.scenes.values() for a in s.actions]
    by_label: dict[str, list[Action]] = {}
    for action in actions:
        by_label.setdefault(action.label, []).append(action)

    steps = reader.table_list(entry, "steps", where, required=True)
    if "steps" in entry and not steps and isinstance(entry["steps"], list):
        reader.warn("walkthrough-no-steps", join(where, "steps"), "'steps' is empty.")
    for i, step in steps:
        _check_step(step, join(join(where, "steps"), i), by_label, reader)

    end = reader.string(entry, "end_scene", where, required=True, displayed=False)
    if end is not None and reader.identifier(end, join(where, "end_scene"), "The scene id"):
        scene = role.scenes.get(end)
        if scene is None:
            reader.error(
                "ref-missing-scene",
                join(where, "end_scene"),
                f"end_scene '{end}' does not exist in {role.file}.",
            )
        elif not scene.ending:
            reader.warn(
                "walkthrough-end-not-ending",
                join(where, "end_scene"),
                f"end_scene '{end}' is not marked ending = true.",
            )

    set_anywhere = {f for a in actions for _, f in a.set_flags}
    for i, flag in reader.id_list(entry, "flags", where, "The flag name"):
        if flag not in set_anywhere:
            reader.error(
                "flag-never-set",
                join(join(where, "flags"), i),
                f"The walkthrough expects flag '{flag}' but no action in {role.file} sets it.",
            )
    for i, item in reader.id_list(entry, "items", where, "The item id"):
        if item not in role.items:
            reader.error(
                "ref-missing-item",
                join(join(where, "items"), i),
                f"The walkthrough expects item '{item}', which is not declared in {role.file}.",
            )


def _check_step(
    step: dict[str, Any], where: str, by_label: dict[str, list[Action]], reader: Reader
) -> None:
    reader.check_keys(step, _STEP_KEYS, where)
    label = reader.string(step, "choose", where, required=True, displayed=False)
    answer = reader.string(step, "answer", where, displayed=False)
    if label is None:
        return
    matches = by_label.get(label)
    if not matches:
        reader.error(
            "walkthrough-label-missing",
            join(where, "choose"),
            f"No action in this role is labelled '{label}'. Labels must match exactly.",
        )
        return
    prompts = [a for a in matches if a.is_prompt]
    if prompts and len(prompts) == len(matches):
        if answer is None:
            reader.error(
                "walkthrough-answer-missing",
                where,
                f"'{label}' is a prompt action, so this step needs an answer = \"...\".",
            )
        elif all(len(rules.normalize_answer(answer)) > a.max_length for a in prompts):
            reader.warn(
                "walkthrough-answer-too-long",
                join(where, "answer"),
                f"The answer is longer than max_length for '{label}', so it cannot be typed.",
            )
    elif not prompts and answer is not None:
        reader.error(
            "walkthrough-answer-unexpected",
            join(where, "answer"),
            f"'{label}' is not a prompt action, so the step must not have an answer.",
        )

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
from .role_file import INPUT_LINE_LIMIT

_TOP_KEYS = ("roles",)
_ROLE_KEYS = ("steps", "end_scene", "flags", "items")
_STEP_KEYS = ("choose", "hidden", "answer", "wrong")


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
        by_label.setdefault(rules.displayed(action.label), []).append(action)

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
            reader.error(
                "walkthrough-end-not-ending",
                join(where, "end_scene"),
                f"end_scene '{end}' is not an ending. A walkthrough must finish the role's story: "
                "mark the scene ending = true or name the ending scene.",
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
    choose = reader.string(step, "choose", where, displayed=False)
    hidden = reader.string(step, "hidden", where, displayed=False)
    answer = reader.string(step, "answer", where, displayed=False)
    reader.boolean(step, "wrong", where)  # type-checked here; its meaning is for the engine
    forms = "{ choose }, { choose, answer }, { choose, answer, wrong = true } or { hidden }"
    if ("choose" in step) == ("hidden" in step):
        reader.error(
            "walkthrough-step-form",
            where,
            f"A step needs exactly one of 'choose' or 'hidden'. The forms are: {forms}.",
        )
        return
    if "hidden" in step and ("answer" in step or "wrong" in step):
        reader.error(
            "walkthrough-step-form",
            where,
            "A 'hidden' step checks that no action has the label, so it takes no 'answer' "
            "or 'wrong'.",
        )
        return
    if "wrong" in step and "answer" not in step:
        reader.error(
            "walkthrough-step-form",
            join(where, "wrong"),
            "'wrong' only makes sense with an 'answer' (the answer the engine must reject).",
        )
    label = choose if choose is not None else hidden
    key = "choose" if choose is not None else "hidden"
    if label is None:
        return
    matches = by_label.get(rules.displayed(label))
    if not matches:
        reader.error(
            "walkthrough-label-missing",
            join(where, key),
            f"No action in this role is labelled '{label}'. Labels must match what the player "
            "sees (after the typographic conversions)."
            + (
                " A typo here would make the 'hidden' check pass for the wrong reason."
                if hidden
                else ""
            ),
        )
        return
    if hidden is not None:
        return
    _check_answer(label, answer, matches, where, reader)


def _check_answer(
    label: str, answer: str | None, matches: list[Action], where: str, reader: Reader
) -> None:
    prompts = [a for a in matches if a.is_prompt]
    if not prompts:
        if answer is not None:
            reader.error(
                "walkthrough-answer-unexpected",
                join(where, "answer"),
                f"'{label}' is not a prompt action, so the step must not have an answer.",
            )
        return
    if len(prompts) != len(matches):
        return  # the label is shared by a prompt and a plain action: cannot tell which
    if answer is None:
        reader.error(
            "walkthrough-answer-missing",
            where,
            f"'{label}' is a prompt action, so this step needs an answer = \"...\".",
        )
        return
    here = join(where, "answer")
    bad = [c for c in answer if not " " <= c <= "~"]
    if bad:
        reader.error(
            "walkthrough-answer-not-typeable",
            here,
            f"The answer contains {rules.describe_char(bad[0])}, which cannot be typed. Use "
            "printable ASCII and ordinary spaces.",
        )
    elif len(answer) > INPUT_LINE_LIMIT or all(
        len(rules.normalize_answer(answer)) > a.max_length for a in prompts
    ):
        reader.error(
            "walkthrough-answer-too-long",
            here,
            f"The answer cannot be typed at '{label}': it is longer than max_length "
            f"(spaces do not count) or than the {INPUT_LINE_LIMIT}-character input line.",
        )

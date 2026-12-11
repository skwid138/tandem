"""Validation of one role file: fields, types, identifiers, lengths and local rules."""

from __future__ import annotations

from typing import Any

from . import rules
from .model import Action, Detail, Reference, Scene, parse_clue
from .reader import Reader, join

DEFAULT_MAX_LENGTH = 24
MAX_MAX_LENGTH = 32
# The input line holds at most this many characters in total, spaces included.
INPUT_LINE_LIMIT = 32
PROMPT_LIMIT = 120

ITEM_NAME_LIMIT = 30
SCENE_TITLE_LIMIT = 38
ACTION_LABEL_LIMIT = 36

_ROLE_KEYS = ("items", "scenes")
_ITEM_KEYS = ("name", "description")
_SCENE_KEYS = ("title", "text", "ending", "details", "actions", "image")
_DETAIL_KEYS = ("show_if", "text")
_ACTION_KEYS = (
    "label",
    "show_if",
    "text",
    "clear",
    "set",
    "take",
    "give",
    "goto",
    "prompt",
    "answers",
    "max_length",
    "wrong_text",
    "clue",
    "derived_from",
)
# Keys that only make sense on a prompt action.
_PROMPT_ONLY = ("answers", "max_length", "wrong_text", "clue", "derived_from")
# Said wherever derived_from is reported, so no message suggests more than is checked.
DERIVED_NOTE = (
    "For derived_from the validator checks only that each place exists, not that the answer "
    "can be worked out from them: a playtest shows that."
)


def parse_role_file(
    data: dict[str, Any], file: str, reader: Reader
) -> tuple[dict[str, str], dict[str, Scene], dict[str, list[str]]]:
    """Returns (items: id -> location, scenes: id -> Scene, item id -> readable texts)."""
    reader.check_keys(data, _ROLE_KEYS, "")
    items: dict[str, str] = {}
    item_texts: dict[str, list[str]] = {}
    scenes: dict[str, Scene] = {}

    items_table = reader.table(data, "items", "", required=False)
    for item_id, item in (items_table or {}).items():
        where = join("items", item_id)
        if not reader.identifier(item_id, where, "The item id"):
            continue
        if not isinstance(item, dict):
            reader.error("field-type", where, f"'{item_id}' must be a table [items.{item_id}].")
            continue
        reader.check_keys(item, _ITEM_KEYS, where)
        name = reader.string(item, "name", where, required=True, max_len=ITEM_NAME_LIMIT)
        description = reader.string(item, "description", where, required=True)
        items[item_id] = where
        item_texts[item_id] = [name or "", description or ""]

    scenes_table = reader.table(data, "scenes", "", required=True)
    for scene_id, scene in (scenes_table or {}).items():
        where = join("scenes", scene_id)
        if not reader.identifier(scene_id, where, "The scene id"):
            continue
        if not isinstance(scene, dict):
            reader.error("field-type", where, f"'{scene_id}' must be a table [scenes.{scene_id}].")
            continue
        scenes[scene_id] = _parse_scene(scene_id, scene, where, reader)
    return items, scenes, item_texts


def _parse_scene(scene_id: str, scene: dict[str, Any], where: str, reader: Reader) -> Scene:
    reader.check_keys(scene, _SCENE_KEYS, where)
    reader.string(scene, "title", where, required=True, max_len=SCENE_TITLE_LIMIT)
    text = reader.string(scene, "text", where, required=True) or ""
    ending = reader.boolean(scene, "ending", where)
    if "image" in scene:
        reader.warn(
            "image-not-supported",
            join(where, "image"),
            "Images are reserved for a later version and are not displayed yet. "
            "The scene will show only its text.",
        )

    details = [
        _parse_detail(d, join(where, f"details[{i}]"), reader)
        for i, d in reader.table_list(scene, "details", where, required=False)
    ]
    action_entries = reader.table_list(scene, "actions", where, required=False)
    actions = [_parse_action(a, join(where, f"actions[{i}]"), reader) for i, a in action_entries]
    declared = "actions" in scene
    parsed = Scene(scene_id, where, ending, text, details, actions, declared)

    if ending and actions:
        reader.error(
            "ending-has-actions",
            join(where, "actions"),
            f"Scene '{scene_id}' is an ending (ending = true) but has actions. An ending "
            "finishes the story, so remove its actions or set ending = false.",
        )
    if not ending and not actions:
        reader.warn(
            "scene-dead-end",
            where,
            f"Scene '{scene_id}' has no actions and is not an ending, so the player would be "
            "stuck. Add actions or set ending = true.",
        )
    _check_duplicate_labels(parsed, reader)
    return parsed


def _parse_detail(detail: dict[str, Any], where: str, reader: Reader) -> Detail:
    reader.check_keys(detail, _DETAIL_KEYS, where)
    conditions = reader.conditions(detail, where)
    text = reader.string(detail, "text", where, required=True) or ""
    return Detail(where, conditions, text)


def _parse_action(action: dict[str, Any], where: str, reader: Reader) -> Action:
    reader.check_keys(action, _ACTION_KEYS, where)
    label = reader.string(action, "label", where, required=True, max_len=ACTION_LABEL_LIMIT) or ""
    conditions = reader.conditions(action, where)
    text = reader.string(action, "text", where) or ""
    set_flags = reader.id_list(action, "set", where, "The flag name")
    clear_flags = reader.id_list(action, "clear", where, "The flag name")
    take = reader.id_list(action, "take", where, "The item id")
    give = reader.id_list(action, "give", where, "The item id")

    goto = reader.string(action, "goto", where, displayed=False)
    if goto is not None:
        reader.identifier(goto, join(where, "goto"), "The scene id")

    is_prompt = "prompt" in action
    answers: list[str] = []
    max_length = DEFAULT_MAX_LENGTH
    clue: str | None = None
    derived_from: list[tuple[int, Reference]] = []
    derived_from_well_formed = True
    if is_prompt:
        reader.string(action, "prompt", where, required=True, max_len=PROMPT_LIMIT)
        reader.string(action, "wrong_text", where)
        answers = _parse_answers(action, where, reader)
        given = reader.integer(action, "max_length", where, minimum=1, maximum=MAX_MAX_LENGTH)
        max_length = given if given is not None else DEFAULT_MAX_LENGTH
        clue = reader.string(action, "clue", where, displayed=False)
        if clue is not None and parse_clue(clue) is None:
            _report_clue_format(clue, join(where, "clue"), reader, "The clue")
        derived_from, derived_from_well_formed = _parse_derived_from(action, where, reader)
        # By key, not by parsed value: the engine refuses both keys together whatever they hold.
        if "clue" in action and "derived_from" in action:
            reader.error(
                "clue-conflict",
                join(where, "derived_from"),
                "Use either 'clue' (the answer is written in that place, and the validator checks "
                "that it is) or 'derived_from' (the players work the answer out from those "
                "places), not both.",
            )
        _check_answer_lengths(answers, max_length, where, reader)
    else:
        for key in _PROMPT_ONLY:
            if key not in action:
                continue
            if key == "answers":
                reader.error(
                    "answers-without-prompt",
                    join(where, key),
                    "'answers' only works together with a 'prompt'. Add a prompt (the question "
                    "shown to the player) or remove 'answers'.",
                )
            else:
                reader.warn(
                    "prompt-field-without-prompt",
                    join(where, key),
                    f"'{key}' is ignored because this action has no 'prompt'.",
                )
    if not text.strip() and goto is None:
        reader.warn(
            "action-no-feedback",
            where,
            f"Choosing '{label}' shows nothing and goes nowhere, so it seems to do nothing"
            f"{' (even when the answer is right)' if is_prompt else ''}. "
            "Give it a 'text' or a 'goto'.",
        )
    return Action(
        where, label, conditions, text, is_prompt, answers, max_length, clue, goto,
        set_flags, clear_flags, take, give, derived_from, derived_from_well_formed,
    )  # fmt: skip


def _parse_answers(action: dict[str, Any], where: str, reader: Reader) -> list[str]:
    key_where = join(where, "answers")
    if "answers" not in action:
        reader.error(
            "prompt-answers-missing",
            key_where,
            "This action has a 'prompt' but no 'answers'. List the accepted answers, "
            'for example answers = ["FERN"].',
        )
        return []
    answers = reader.string_list(action, "answers", where)
    if not answers and isinstance(action["answers"], list):
        reader.error(
            "prompt-answers-missing", key_where, "'answers' is empty. List at least one answer."
        )
    out: list[str] = []
    for i, answer in enumerate(answers):
        slot = join(key_where, i)
        if not rules.normalize_answer(answer):
            reader.error("answer-empty", slot, "This answer is empty once spaces are removed.")
            continue
        bad = [c for c in answer if not " " <= c <= "~"]
        if bad:
            reader.error(
                "answer-not-typeable",
                slot,
                f"The answer contains {rules.describe_char(bad[0])}, which cannot be typed on "
                "the device keyboard. Use printable ASCII; the only whitespace allowed is an "
                "ordinary space (answers are not converted like displayed text).",
            )
            continue
        out.append(answer)
    return out


def _check_answer_lengths(answers: list[str], max_length: int, where: str, reader: Reader) -> None:
    for i, answer in enumerate(answers):
        typed = len(rules.normalize_answer(answer))
        if len(answer) > INPUT_LINE_LIMIT:
            reader.error(
                "answer-exceeds-max-length",
                join(join(where, "answers"), i),
                f"The answer is {len(answer)} characters with its spaces, but the input line "
                f"holds at most {INPUT_LINE_LIMIT}. Shorten the answer.",
            )
            continue
        if typed > max_length:
            reader.error(
                "answer-exceeds-max-length",
                join(join(where, "answers"), i),
                f"The answer needs {typed} characters but the input limit (max_length) is "
                f"{max_length}, so a player can never type it. Raise max_length (at most "
                f"{MAX_MAX_LENGTH}) or shorten the answer.",
            )


def _parse_derived_from(
    action: dict[str, Any], where: str, reader: Reader
) -> tuple[list[tuple[int, Reference]], bool]:
    """The well-formed references of a prompt's `derived_from`, with their list index, each
    listed once; and whether every entry was well formed."""
    if "derived_from" not in action:
        return [], True
    key_where = join(where, "derived_from")
    value = action["derived_from"]
    if not isinstance(value, list):
        reader.error(
            "field-type",
            key_where,
            "'derived_from' must be a list of places, like "
            '["archivist:stacks", "gardener:item:card"].',
        )
        return [], False
    if not value:
        reader.error(
            "field-empty",
            key_where,
            "'derived_from' is empty. List the places the players combine to work out the "
            "answer, or remove it.",
        )
        return [], False
    out: list[tuple[int, Reference]] = []
    first: dict[Reference, int] = {}
    well_formed = True
    for i, ref in enumerate(value):
        slot = join(key_where, i)
        if not isinstance(ref, str):
            reader.error("field-type", slot, "Entries of 'derived_from' must be text in quotes.")
            well_formed = False
            continue
        parsed = parse_clue(ref)
        if parsed is None:
            _report_clue_format(ref, slot, reader, "The derived_from entry")
            well_formed = False
        elif parsed in first:
            reader.warn(
                "clue-duplicate",
                slot,
                f"'{ref}' is already listed in derived_from (entry {first[parsed] + 1}). "
                "Remove the repeat.",
            )
        else:
            first[parsed] = i
            out.append((i, parsed))
    return out, well_formed


def _report_clue_format(ref: str, where: str, reader: Reader, what: str) -> None:
    reader.error(
        "clue-format",
        where,
        f"{what} '{ref}' must look like \"role_id:scene_id\" (for example "
        '"gardener:greenhouse") or "role_id:item:item_id" (for example '
        '"archivist:item:note").',
    )


def _check_duplicate_labels(scene: Scene, reader: Reader) -> None:
    seen: dict[str, int] = {}
    for i, action in enumerate(scene.actions):
        key = rules.displayed(action.label)
        if key in seen:
            reader.warn(
                "label-duplicate",
                join(action.location, "label"),
                f"Scene '{scene.id}' already has an action labelled '{action.label}' "
                f"(actions[{seen[key]}]), once converted to the text shown on screen. "
                "Walkthroughs pick actions by label, so give them different labels.",
            )
        else:
            seen[key] = i

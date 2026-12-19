"""Whether the largest save record a role's play can make fits the engine's record limit.

The engine writes a role's progress as one text record (engine/src/save.cpp,
encodeSaveRecord; docs/adr/0004-save-slots.md) and refuses to save one over
MAX_RECORD_BYTES, so play then shows "Saving failed". record_bytes() follows the encoder
byte for byte; the engine's tests and these check it against the same vectors
(engine/tests/data/save-record-sizes.txt).
"""

from __future__ import annotations

from .findings import Sink
from .model import Role

# kMaxSaveRecordBytes in engine/src/save.hpp.
MAX_RECORD_BYTES = 4096
# The longest sequence the encoder writes: 2^64 - 1, in decimal.
_MAX_SEQUENCE_DIGITS = len(str(2**64 - 1))


def record_bytes(
    adventure_id: str, role_id: str, scene: str, flags: list[str], items: list[str]
) -> int:
    """Bytes of a record of this state at the largest sequence the encoder writes.

    Lines: "tandem-save 1", "seq N", "adventure <id>", "role <id>", "scene <id>", "flags"
    and "items" each followed by " <id>" per entry, and "crc" with eight hex digits, each
    ending in a newline. Ids are identifiers, so nothing is escaped. Each list counts each
    name once, as the encoder writes it.
    """
    lists = sum(1 + len(f) for f in set(flags)) + sum(1 + len(i) for i in set(items))
    return (
        len("tandem-save 1\n")
        + len("seq ")
        + _MAX_SEQUENCE_DIGITS
        + 1
        + len("adventure ")
        + len(adventure_id)
        + 1
        + len("role ")
        + len(role_id)
        + 1
        + len("scene ")
        + len(scene)
        + 1
        + len("flags")
        + len("items")
        + 2
        + lists
        + len("crc ")
        + 8
        + 1
    )


def check_save_records(adventure_id: object, roles: dict[str, Role], sink: Sink) -> None:
    """Refuse a role whose play can make a record over the limit.

    A bound, not a search: it takes the longest scene id, every flag some action sets and
    every item some action gives, all at once, which play may never reach together. Flags
    only read or cleared, and items never given, can't be in a record play makes. A save
    carried over from earlier content can also hold flags this content no longer mentions;
    the engine keeps them, they aren't counted here, and they count against the same limit.
    """
    if not isinstance(adventure_id, str):
        return  # reported elsewhere
    for role in roles.values():
        if not role.loaded or not role.scenes:
            continue
        actions = [a for scene in role.scenes.values() for a in scene.actions]
        flags = [flag for a in actions for _, flag in a.set_flags]
        items = [item for a in actions for _, item in a.give]
        scene = max(role.scenes, key=len)
        size = record_bytes(adventure_id, role.id, scene, flags, items)
        if size > MAX_RECORD_BYTES:
            sink.error(
                role.file,
                "save-record-too-large",
                "",
                f"With every flag its actions set and every item they give held at once, in "
                f"its longest scene, a save of this role's progress would take {size:,} bytes, "
                f"more than the {MAX_RECORD_BYTES:,} a save can hold, so saving could fail in "
                "play. Use shorter flag, item or scene ids, or fewer flags.",
            )

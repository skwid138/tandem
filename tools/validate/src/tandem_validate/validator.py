"""Validates an adventure directory."""

from __future__ import annotations

import errno
from pathlib import Path
from typing import Any

from . import crosscheck, save_record, walkthrough
from .findings import Finding, Sink
from .model import Role
from .reader import Reader, join
from .role_file import parse_role_file
from .toml_io import load_toml, present
from .wording import humanize

SUPPORTED_FORMAT = 1
DEFAULT_TEXT_SPEED = 60
EXAMPLE_ID = "example"
ADVENTURE_MAX_BYTES = 8192
ROLE_MAX_BYTES = 24576
WALKTHROUGH_MAX_BYTES = 65536
ADVENTURE_MAX_COUNT = 512
ROLE_MAX_COUNT = 1536
WALKTHROUGH_MAX_COUNT = 8192
TITLE_LIMIT = 38
# The engine's rule for adventure and role ids, [a-z][a-z0-9_]{0,31} (kMaxSaveIdChars): an
# adventure id names its save directory and a role id its save files, and both go into every save
# record.
SAVE_ID_LIMIT = 32
ROLE_NAME_LIMIT = 30
ROLE_DESCRIPTION_LIMIT = 160

_ADVENTURE_KEYS = ("format", "id", "title", "text_speed", "roles")
_ROLE_ENTRY_KEYS = ("id", "name", "description", "start", "file")
_RESERVED_FILES = ("adventure.toml", "walkthrough.toml")
# The longest file name the storage can hold: 255 bytes on the SD card's FAT long names, APFS and
# ext4. A role file name is printable ASCII, so that is 255 characters. Checked by length because
# Python 3.14's Path.is_file() returns False for a longer name, where 3.12 and 3.13 raised
# ENAMETOOLONG; that error stays a fallback for a path the OS refuses as a whole.
FILE_NAME_LIMIT = 255


def validate(root: Path) -> list[Finding]:
    """Validate the adventure in `root`. Raises OSError if a file cannot be read."""
    sink = Sink()
    adventure = load_toml(
        root / "adventure.toml", "adventure.toml", sink, ADVENTURE_MAX_BYTES, ADVENTURE_MAX_COUNT
    )
    roles: dict[str, Role] = {}
    if adventure is not None:
        roles = _load_roles(root, adventure, sink)

    walk_path = root / "walkthrough.toml"
    if present(walk_path):
        walk = load_toml(
            walk_path, "walkthrough.toml", sink, WALKTHROUGH_MAX_BYTES, WALKTHROUGH_MAX_COUNT
        )
        if walk is not None and roles:
            walkthrough.check_walkthrough(walk, roles, sink)

    crosscheck.check_roles(roles, sink)
    if adventure is not None:
        save_record.check_save_records(adventure.get("id"), roles, sink)
    return humanize(_sorted(sink.findings), roles)


def _sorted(findings: list[Finding]) -> list[Finding]:
    order = {"error": 0, "warning": 1}
    return sorted(findings, key=lambda f: (f.file, order[f.severity], f.location, f.code))


def _load_roles(root: Path, adventure: dict[str, Any], sink: Sink) -> dict[str, Role]:
    reader = Reader(sink, "adventure.toml")
    reader.check_keys(adventure, _ADVENTURE_KEYS, "")
    _check_header(adventure, reader, _is_repo_example(root))

    entries = reader.table_list(adventure, "roles", "", required=True)
    if "roles" in adventure and not entries and isinstance(adventure["roles"], list):
        reader.error("field-missing", "roles", "At least one [[roles]] entry is required.")

    roles: dict[str, Role] = {}
    for index, entry in entries:
        role = _load_role(root, entry, join("roles", index), reader, roles)
        if role is not None:
            roles[role.id] = role
    _warn_unlisted_files(root, roles, reader)
    return roles


def _check_header(adventure: dict[str, Any], reader: Reader, is_repo_example: bool) -> None:
    fmt = adventure.get("format")
    if "format" not in adventure:
        reader.error(
            "format-missing",
            "format",
            f"'format' is required. Add format = {SUPPORTED_FORMAT} at the top of the file.",
        )
    elif isinstance(fmt, bool) or not isinstance(fmt, int):
        reader.error(
            "field-type",
            "format",
            f"'format' must be the whole number {SUPPORTED_FORMAT} (no quotes, no decimal point).",
        )
    elif fmt != SUPPORTED_FORMAT:
        reader.error(
            "format-unsupported",
            "format",
            f"This validator and engine understand format = {SUPPORTED_FORMAT}, "
            f"but the file says {fmt}.",
        )
    ident = reader.string(adventure, "id", "", required=True, displayed=False)
    if ident is not None:
        if reader.identifier(ident, "id", "The adventure id") and len(ident) > SAVE_ID_LIMIT:
            reader.error(
                "id-too-long",
                "id",
                f"The adventure id is {len(ident)} characters long, but the limit is "
                f"{SAVE_ID_LIMIT}: the id names the adventure's save directory. Shorten it.",
            )
        if ident == EXAMPLE_ID and not is_repo_example:
            reader.warn(
                "adventure-id-example",
                "id",
                "This adventure uses the id 'example', which belongs to the repository's example. "
                "Saves are kept per id, so this adventure and the example would overwrite each "
                "other's progress. Choose your own id.",
            )
    reader.string(adventure, "title", "", required=True, max_len=TITLE_LIMIT)
    reader.integer(adventure, "text_speed", "", minimum=0)


def _load_role(
    root: Path, entry: dict[str, Any], where: str, reader: Reader, known: dict[str, Role]
) -> Role | None:
    reader.check_keys(entry, _ROLE_ENTRY_KEYS, where)
    role_id = reader.string(entry, "id", where, required=True, displayed=False)
    name = reader.string(entry, "name", where, required=True, max_len=ROLE_NAME_LIMIT)
    reader.string(entry, "description", where, required=True, max_len=ROLE_DESCRIPTION_LIMIT)
    start = reader.string(entry, "start", where, required=True, displayed=False)
    file = reader.string(entry, "file", where, required=True, displayed=False)
    if start is not None:
        reader.identifier(start, join(where, "start"), "The scene id")
    if role_id is None or file is None:
        return None
    if not reader.identifier(role_id, join(where, "id"), "The role id"):
        return None
    if len(role_id) > SAVE_ID_LIMIT:
        # Reported, but the role is still read, so references to it don't fail as well.
        reader.error(
            "role-id-too-long",
            join(where, "id"),
            f"The role id is {len(role_id)} characters long, but the limit is {SAVE_ID_LIMIT}: "
            "the id names the role's save files. Shorten it.",
        )
    if role_id in known:
        reader.error(
            "role-duplicate",
            join(where, "id"),
            f"Two roles are called '{role_id}'. Role ids must be unique.",
        )
        return None
    unavailable = Role(role_id, role_id, file, start or "", join(where, "start"), loaded=False)
    problem = _file_name_problem(file)
    if problem is not None:
        reader.error("role-file-path", join(where, "file"), f"'{file}' {problem}")
        return unavailable
    try:
        # A link counts as there, even a dangling one: load_toml reports it as a link.
        exists = (root / file).is_file() or (root / file).is_symlink()
    except OSError as exc:
        if exc.errno != errno.ENAMETOOLONG:
            raise
        reader.error(
            "role-file-path", join(where, "file"), f"'{file}' is too long for a file name."
        )
        return unavailable
    if not exists:
        reader.error(
            "role-file-missing",
            join(where, "file"),
            f"Role '{role_id}' names the file '{file}', which does not exist next to "
            "adventure.toml.",
        )
        return unavailable
    data = load_toml(root / file, file, reader.sink, ROLE_MAX_BYTES, ROLE_MAX_COUNT)
    if data is None:
        return unavailable
    items, scenes, item_texts = parse_role_file(data, file, Reader(reader.sink, file))
    return Role(
        role_id,
        name or role_id,
        file,
        start or "",
        join(where, "start"),
        scenes,
        items,
        item_texts=item_texts,
    )


def _warn_unlisted_files(root: Path, roles: dict[str, Role], reader: Reader) -> None:
    listed = {r.file for r in roles.values()} | set(_RESERVED_FILES)
    for path in sorted(root.glob("*.toml")):
        if path.name not in listed:
            reader.sink.warn(
                path.name,
                "file-unlisted",
                "",
                f"{path.name} is not used: no role in adventure.toml names it as its file.",
            )


def _file_name_problem(file: str) -> str | None:
    """The engine's rule: a plain file name next to adventure.toml."""
    if file in _RESERVED_FILES:
        return "cannot be adventure.toml or walkthrough.toml: name the role's own file."
    if any(c in file for c in "/\\:") or file.startswith("."):
        return (
            "must be the name of a role file in the same directory as adventure.toml: no "
            "folders ('/', '\\'), no ':' and no leading '.'."
        )
    if not file or not all(" " <= c <= "~" for c in file):
        return "must be a non-empty file name of printable ASCII characters."
    if len(file) > FILE_NAME_LIMIT:
        return (
            f"is too long for a file name: {len(file)} characters, where the limit is "
            f"{FILE_NAME_LIMIT}."
        )
    return None


def _is_repo_example(root: Path) -> bool:
    """True for <anything>/content/example, the one place the id 'example' belongs."""
    resolved = root.resolve()
    return resolved.name == "example" and resolved.parent.name == "content"

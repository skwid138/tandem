"""The largest save record a role's play can make must fit the engine's 4,096-byte record."""

from __future__ import annotations

from pathlib import Path

import pytest

from tandem_validate.save_record import MAX_RECORD_BYTES, record_bytes
from tandem_validate.validator import validate

from .fixtures import build, has

# The engine's tests check these sizes against its encoder (engine/tests/test_save.cpp).
VECTORS = (
    Path(__file__).resolve().parents[3] / "engine" / "tests" / "data" / "save-record-sizes.txt"
)


def _vectors() -> list[tuple[int, str, str, str, list[str], list[str]]]:
    out = []
    for line in VECTORS.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        size, adventure, role, scene, flags, items = line.split(" ")
        out.append(
            (
                int(size),
                adventure,
                role,
                scene,
                [] if flags == "-" else flags.split(","),
                [] if items == "-" else items.split(","),
            )
        )
    return out


def test_the_size_rule_is_the_engines_encoder() -> None:
    vectors = _vectors()
    assert len(vectors) >= 7
    assert any(v[0] == MAX_RECORD_BYTES for v in vectors)
    for size, adventure, role, scene, flags, items in vectors:
        assert record_bytes(adventure, role, scene, flags, items) == size, (adventure, role)


def _role_with_flags(names: list[str]) -> str:
    """beta.toml whose button sets every flag in `names`, each read so none is unused."""
    flags = ", ".join(f'"{n}"' for n in names)
    return (
        "[scenes.lab]\n"
        'title = "Lab"\n'
        'text = "A panel reads 4, 2."\n\n'
        "[[scenes.lab.actions]]\n"
        'label = "Press the button"\n'
        f"set = [{flags}]\n"
        'goto = "done"\n\n'
        "[scenes.done]\n"
        'title = "Done"\n'
        'text = "All finished."\n'
        "ending = true\n\n"
        "[[scenes.done.details]]\n"
        f"show_if = [{flags}]\n"
        'text = "Every light is on."\n'
    )


def _flags_for(total: int) -> list[str]:
    """Flag ids that make beta's worst-case record exactly `total` bytes."""
    base = record_bytes("demo", "beta", "done", [], [])
    names: list[str] = []
    while base + sum(1 + len(n) for n in names) + 10 <= total:
        names.append(f"flag_{len(names):04d}")
    rest = total - base - sum(1 + len(n) for n in names) - 1
    names.append("z" * rest)
    assert record_bytes("demo", "beta", "done", names, []) == total
    return names


@pytest.mark.parametrize(
    ("total", "invalid"), [(MAX_RECORD_BYTES, False), (MAX_RECORD_BYTES + 1, True)]
)
def test_a_role_whose_largest_record_is_over_the_limit_is_refused(
    tmp_path: Path, total: int, invalid: bool
) -> None:
    root = build(tmp_path)
    (root / "beta.toml").write_text(_role_with_flags(_flags_for(total)), encoding="utf-8")
    findings = validate(root)
    assert has(findings, "error", "save-record-too-large") is invalid
    if invalid:
        (f,) = [f for f in findings if f.code == "save-record-too-large"]
        assert f.file == "beta.toml"
        assert f"{MAX_RECORD_BYTES + 1:,}" in f.message and "4,096" in f.message


def test_only_flags_an_action_sets_and_items_one_gives_count(tmp_path: Path) -> None:
    # Read-only flags and items never given can't be in a save made by play.
    # Forty of 100 characters, about 4 KB in all: counted, they would cross the limit.
    read_only = ", ".join(f'"{"q" * 96}{k:04d}"' for k in range(40))
    root = build(
        tmp_path,
        beta=(
            '[[scenes.lab.actions]]\nlabel = "Press the button"',
            f'[[scenes.lab.actions]]\nlabel = "Look"\nshow_if = [{read_only}]\ntext = "Dark."\n\n'
            '[[scenes.lab.actions]]\nlabel = "Press the button"',
        ),
    )
    assert not has(validate(root), "error", "save-record-too-large")


def test_the_longest_scene_id_counts(tmp_path: Path) -> None:
    names = _flags_for(MAX_RECORD_BYTES)
    root = build(tmp_path)
    role = _role_with_flags(names).replace("done", "done" + "x" * 1)
    (root / "beta.toml").write_text(role, encoding="utf-8")
    assert has(validate(root), "error", "save-record-too-large")


def test_the_reference_adventures_are_far_below_the_limit() -> None:
    from tandem_validate.validator import validate as run

    content = Path(__file__).resolve().parents[3] / "content"
    for name in ("example", "lighthouse"):
        findings = run(content / name)
        assert not has(findings, "error", "save-record-too-large"), name


def _role_with_items(ids: list[str], extra_set: str = "") -> str:
    """beta.toml whose button gives every item in `ids` (each declared) and sets `extra_set`."""
    items = "".join(f'[items.{i}]\nname = "Thing"\ndescription = "A thing."\n\n' for i in ids)
    given = ", ".join(f'"{i}"' for i in ids)
    return (
        items + "[scenes.lab]\n"
        'title = "Lab"\n'
        'text = "A panel reads 4, 2."\n\n'
        "[[scenes.lab.actions]]\n"
        'label = "Press the button"\n'
        f"give = [{given}]\n"
        f"{extra_set}"
        'goto = "done"\n\n'
        "[scenes.done]\n"
        'title = "Done"\n'
        'text = "All finished."\n'
        "ending = true\n"
    )


def test_items_some_action_gives_count(tmp_path: Path) -> None:
    base = record_bytes("demo", "beta", "done", [], [])
    # Long ids, so the role file stays within its own size limit.
    ids = [f"item_{'x' * 50}_{k:04d}" for k in range((MAX_RECORD_BYTES - base) // 61 + 1)]
    assert record_bytes("demo", "beta", "done", [], ids) > MAX_RECORD_BYTES
    root = build(tmp_path)
    (root / "beta.toml").write_text(_role_with_items(ids), encoding="utf-8")
    assert has(validate(root), "error", "save-record-too-large")


def test_a_flag_set_twice_counts_once_and_one_only_cleared_not_at_all(tmp_path: Path) -> None:
    # Exactly at the limit with each flag once; setting them again, or clearing a long flag
    # no action sets, mustn't push it over.
    names = _flags_for(MAX_RECORD_BYTES)
    role = _role_with_flags(names)
    flags = ", ".join(f'"{n}"' for n in names)
    again = f'[[scenes.lab.actions]]\nlabel = "Again"\nset = [{flags}]\nclear = ["{"c" * 100}"]\n\n'
    role = role.replace("[scenes.done]\n", again + "[scenes.done]\n", 1)
    root = build(tmp_path)
    (root / "beta.toml").write_text(role, encoding="utf-8")
    assert [f.code for f in validate(root) if f.severity == "error"] == []

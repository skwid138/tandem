"""Size limits, hostile input, file-name rule and the example id."""

from __future__ import annotations

import errno
import os
import shutil
import tracemalloc
from pathlib import Path

import pytest

from tandem_validate.validator import validate

from .fixtures import build, findings_for, has
from .test_example import EXAMPLE


def pad(root: Path, name: str, size: int) -> None:
    path = root / name
    text = path.read_text(encoding="utf-8")
    path.write_text(text + "\n#" + "x" * (size - len(text) - 2), encoding="utf-8")


@pytest.mark.parametrize(
    ("name", "limit"),
    [("adventure.toml", 8192), ("alpha.toml", 24576), ("walkthrough.toml", 65536)],
)
def test_file_size_limit(tmp_path: Path, name: str, limit: int) -> None:
    root = build(_mk(tmp_path, "ok"))
    pad(root, name, limit)
    assert not has(validate(root), "error", "file-too-large")
    over = build(_mk(tmp_path, "over"))
    pad(over, name, limit + 1)
    findings = validate(over)
    assert has(findings, "error", "file-too-large")
    assert [f.file for f in findings if f.code == "file-too-large"] == [name]


def _mk(base: Path, name: str) -> Path:
    path = base / name
    path.mkdir()
    return path


@pytest.mark.parametrize("name", ["adventure.toml", "alpha.toml", "walkthrough.toml"])
def test_far_too_large_file_is_not_read_whole(tmp_path: Path, name: str) -> None:
    # The size check reads at most one byte past the limit, so a huge file costs no memory.
    root = build(tmp_path)
    with (root / name).open("r+b") as fh:
        fh.truncate(256 << 20)  # sparse: no disk space, but 256 MiB if read whole
    tracemalloc.start()
    try:
        findings = validate(root)
        _, peak = tracemalloc.get_traced_memory()
    finally:
        tracemalloc.stop()
    assert [f.file for f in findings if f.code == "file-too-large"] == [name]
    assert peak < 4 << 20


# The engine's storage opens every path component inside the content root without following
# symlinks (platform/host/host_storage.cpp), so it can't read a linked file; the validator
# refuses one too, instead of passing an adventure the engine then fails to load.
SYMLINKED = [
    ("adventure.toml", [("adventure.toml", "file-symlink")]),
    ("alpha.toml", [("alpha.toml", "file-symlink")]),
    ("walkthrough.toml", [("walkthrough.toml", "file-symlink")]),
]


@pytest.mark.parametrize(("name", "expected"), SYMLINKED)
def test_symlinked_file_is_refused(tmp_path: Path, name: str, expected: list[object]) -> None:
    root = build(_mk(tmp_path, "adventure"))
    outside = _mk(tmp_path, "elsewhere") / name
    (root / name).rename(outside)
    (root / name).symlink_to(outside)
    findings = validate(root)
    assert [(f.file, f.code) for f in findings if f.severity == "error"] == expected


@pytest.mark.parametrize(("name", "expected"), SYMLINKED)
def test_dangling_symlink_is_refused(tmp_path: Path, name: str, expected: list[object]) -> None:
    # Not "missing": the engine reports a link it can't follow as unreadable, not absent.
    root = build(_mk(tmp_path, "adventure"))
    (root / name).unlink()
    (root / name).symlink_to(tmp_path / "nowhere.toml")
    findings = validate(root)
    assert [(f.file, f.code) for f in findings if f.severity == "error"] == expected


# A file swapped for a link or a FIFO between the check and the open (simulated by making the
# check miss it) is an I/O failure, never read through the link or waited on.
@pytest.mark.skipif(not hasattr(os, "O_NOFOLLOW"), reason="needs O_NOFOLLOW (POSIX)")
def test_link_swapped_in_after_the_check_is_not_followed(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    root = build(_mk(tmp_path, "adventure"))
    outside = _mk(tmp_path, "elsewhere") / "alpha.toml"
    (root / "alpha.toml").rename(outside)
    (root / "alpha.toml").symlink_to(outside)
    monkeypatch.setattr(Path, "is_symlink", lambda self: False)
    with pytest.raises(OSError):
        validate(root)


@pytest.mark.skipif(not hasattr(os, "mkfifo"), reason="needs FIFOs (POSIX)")
def test_fifo_swapped_in_after_the_check_is_refused(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    root = build(tmp_path)
    (root / "alpha.toml").unlink()
    os.mkfifo(root / "alpha.toml")
    is_file = Path.is_file
    monkeypatch.setattr(Path, "is_file", lambda self: self.name == "alpha.toml" or is_file(self))
    with pytest.raises(OSError):
        validate(root)


def test_symlink_within_the_adventure_is_refused_too(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "alpha.toml").rename(root / "alpha.real")
    (root / "alpha.toml").symlink_to("alpha.real")
    findings = validate(root)
    assert [(f.file, f.code) for f in findings if f.severity == "error"] == [
        ("alpha.toml", "file-symlink")
    ]


def test_deeply_nested_toml_is_a_finding_not_a_traceback(tmp_path: Path) -> None:
    root = build(tmp_path)
    (root / "beta.toml").write_text("x = " + "[" * 5000 + "]" * 5000 + "\n", encoding="utf-8")
    assert has(validate(root), "error", "toml-too-deep")


def test_deep_nesting_in_a_known_key_is_a_type_error(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, alpha=('answers = ["42"]', 'answers = [[[[["42"]]]]]'))
    assert has(findings, "error", "field-type")


@pytest.mark.parametrize("name", ["a/b.toml", "a\\b.toml", "c:d.toml", ".hidden.toml", "..", "."])
def test_role_file_name_rule(tmp_path: Path, name: str) -> None:
    escaped = name.replace("\\", "\\\\")
    findings = findings_for(tmp_path, adventure=('file = "alpha.toml"', f'file = "{escaped}"'))
    assert has(findings, "error", "role-file-path", "roles[0].file")


def test_role_file_name_too_long_is_a_finding(tmp_path: Path) -> None:
    long_name = "a" * 300 + ".toml"
    findings = findings_for(tmp_path, adventure=('file = "alpha.toml"', f'file = "{long_name}"'))
    assert has(findings, "error", "role-file-path", "roles[0].file")


def test_role_file_name_length_limit_is_255(tmp_path: Path) -> None:
    # Checked by length, not by the OS: Python 3.14's Path.is_file() returns False for an
    # over-long name where 3.12 and 3.13 raised ENAMETOOLONG.
    longest = "a" * 250 + ".toml"
    root = build(_mk(tmp_path, "ok"), adventure=('file = "alpha.toml"', f'file = "{longest}"'))
    (root / "alpha.toml").rename(root / longest)
    assert validate(root) == []
    over = "a" * 251 + ".toml"
    findings = findings_for(
        _mk(tmp_path, "over"), adventure=('file = "alpha.toml"', f'file = "{over}"')
    )
    assert [(f.code, f.location) for f in findings if f.severity == "error"] == [
        ("role-file-path", "roles[0].file")
    ]


def test_path_too_long_for_the_os_is_still_a_finding(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    # A short enough name can still make a path the OS refuses; where is_file() raises
    # ENAMETOOLONG (Python 3.12, 3.13), that is reported as a file-name problem too.
    is_file = Path.is_file

    def too_long(self: Path) -> bool:
        if self.name in ("alpha.toml", "beta.toml"):
            raise OSError(errno.ENAMETOOLONG, "File name too long", str(self))
        return is_file(self)

    root = build(tmp_path)
    monkeypatch.setattr(Path, "is_file", too_long)
    findings = validate(root)
    assert [(f.code, f.location) for f in findings if f.severity == "error"] == [
        ("role-file-path", "roles[0].file"),
        ("role-file-path", "roles[1].file"),
    ]


def test_adventure_id_is_at_most_32_characters(tmp_path: Path) -> None:
    # The engine's rule, [a-z][a-z0-9_]{0,31}: the id names the save directory and is kept in
    # the library's memory.
    longest = "a" + "b" * 31
    assert findings_for(_mk(tmp_path, "ok"), adventure=('id = "demo"', f'id = "{longest}"')) == []
    findings = findings_for(_mk(tmp_path, "over"), adventure=('id = "demo"', f'id = "{longest}c"'))
    assert [(f.severity, f.code, f.location) for f in findings] == [("error", "id-too-long", "id")]
    assert "32" in findings[0].message


def test_malformed_long_adventure_id_reports_the_form_only(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, adventure=('id = "demo"', f'id = "{"A" * 40}"'))
    assert [(f.code, f.location) for f in findings] == [("id-invalid", "id")]


def _rename_role(old: str, new: str) -> dict[str, tuple[str, str]]:
    """Edits that rename role `old` to `new` everywhere the baseline names it."""
    return {
        "adventure": (f'id = "{old}"', f'id = "{new}"'),
        "walkthrough": (f"[roles.{old}]", f"[roles.{new}]"),
    }


def test_role_id_is_at_most_32_characters(tmp_path: Path) -> None:
    # The engine's rule for role ids too, [a-z][a-z0-9_]{0,31}: a role id names its save files
    # and goes into every save record.
    longest = "a" + "b" * 31
    assert findings_for(_mk(tmp_path, "ok"), **_rename_role("alpha", longest)) == []
    findings = findings_for(_mk(tmp_path, "over"), **_rename_role("alpha", longest + "c"))
    assert [(f.severity, f.code, f.location) for f in findings] == [
        ("error", "role-id-too-long", "roles[0].id")
    ]
    assert "32" in findings[0].message


def test_malformed_long_role_id_reports_the_form_only(tmp_path: Path) -> None:
    findings = findings_for(tmp_path, adventure=('id = "alpha"', f'id = "{"A" * 40}"'))
    assert [(f.code, f.location) for f in findings if f.file == "adventure.toml"] == [
        ("id-invalid", "roles[0].id")
    ]


def test_example_id_elsewhere_warns(tmp_path: Path) -> None:
    root = _mk(tmp_path, "copy")
    for f in EXAMPLE.glob("*.toml"):
        shutil.copy(f, root / f.name)
    findings = validate(root)
    assert [(f.severity, f.code) for f in findings] == [("warning", "adventure-id-example")]


def test_example_id_in_the_repo_example_is_fine() -> None:
    assert validate(EXAMPLE) == []


def test_example_id_in_content_example_elsewhere_is_fine(tmp_path: Path) -> None:
    root = tmp_path / "content" / "example"
    root.mkdir(parents=True)
    for f in EXAMPLE.glob("*.toml"):
        shutil.copy(f, root / f.name)
    assert validate(root) == []

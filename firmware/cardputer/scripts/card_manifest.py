#!/usr/bin/env python3
"""SD card preservation evidence: what the device changed on the card (docs/hardware-session-1.md, stages 4 and 8).

  card_manifest.py create --card /Volumes/TANDEM --out MANIFEST.json
  card_manifest.py compare --card /Volumes/TANDEM --before MANIFEST.json

--card must be a volume mounted at /Volumes/<name>, where macOS mounts a
removable volume [S]: an empty or mistyped CARD is refused instead of walking
the current folder or the Mac's own disk.

create   Walks the mounted card and records every folder and file, with each
         file's size and SHA-256, in a manifest that is never overwritten.
compare  Walks the card again and compares. Expected changes are confined to
         tandem/saves (the firmware's only write path, src/main.cpp
         kSavesRoot): anything there is listed, not judged. Any other file or
         folder added, removed or changed in type, size or content is a
         finding.

Left out of both, by exact name, because macOS writes them when it mounts
or browses a volume, not the device:
- at the card's top level: .fseventsd (FSEvents' per-volume store [V Apple,
  File System Events Programming Guide, revised 2012-12-13]),
  .Spotlight-V100, .Trashes, .TemporaryItems [S], and an AppleDouble file
  named ._ plus any of these;
- at any depth: .DS_Store (Finder) and ._.DS_Store [S].
Anything else macOS might add shows up as an addition for the owner to judge.
Symbolic links are recorded with their target, never followed.

What a clean compare establishes: every file outside tandem/saves has the
same bytes as at create (SHA-256), and no file or folder outside it was
added or removed. With a random sentinel file written before create (the
runbook does), the card still holds that file, which another card prepared
the same way would not [I]; a clone of this card, or the file copied onto
another card, would match too, so it is not proof of the physical card.

What it can't establish: anything below the file level (FAT tables, the
boot sector, directory entry order, timestamps, attributes, free space); a
file rewritten with identical bytes; anything inside the excluded names;
anything about tandem/saves beyond its listing (stage 8's resume test is the
evidence that the saves work). It sees one mounted volume, not other
partitions.

Read only. Exit codes: 0 created, or nothing changed outside tandem/saves;
1 something did; 2 usage error (also an existing --out or an unreadable
manifest); 5 the card couldn't be read. JSON on stdout ("version": 1),
messages on stderr. Stdlib only; run with python3 -I.
"""

import argparse
import hashlib
import json
import os
import sys
from pathlib import Path

EXPECTED_CHANGES = "tandem/saves"
VOLUMES = "/Volumes"
ROOT_METADATA = (".fseventsd", ".Spotlight-V100", ".Trashes", ".TemporaryItems")
ANYWHERE_METADATA = (".DS_Store",)
CHUNK = 1024 * 1024


class UsageError(Exception):
    pass


class CardError(Exception):
    pass


def log(msg):
    print(f"card_manifest: {msg}", file=sys.stderr)


def is_metadata(rel):
    """Whether a path (relative, '/'-separated) is macOS's mount metadata."""
    name = rel.rsplit("/", 1)[-1]
    if name in ANYWHERE_METADATA or name in {"._" + n for n in ANYWHERE_METADATA}:
        return True
    return "/" not in rel and (name in ROOT_METADATA or name in {"._" + n for n in ROOT_METADATA})


def is_expected_change(rel):
    return rel == EXPECTED_CHANGES or rel.startswith(EXPECTED_CHANGES + "/")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(CHUNK):
            h.update(chunk)
    return h.hexdigest()


def walk(card):
    """({relative path: entry}, [excluded relative paths]) for everything under the card."""
    entries = {}
    excluded = []

    def visit(folder, prefix):
        try:
            with os.scandir(folder) as it:
                children = sorted(it, key=lambda e: e.name)
        except OSError as e:
            raise CardError(f"cannot list {folder}: {e}") from e
        for child in children:
            rel = prefix + child.name
            if is_metadata(rel):
                excluded.append(rel)
                continue
            try:
                if child.is_symlink():
                    entries[rel] = {"type": "symlink", "target": os.readlink(child.path)}
                elif child.is_dir(follow_symlinks=False):
                    entries[rel] = {"type": "dir"}
                    visit(child.path, rel + "/")
                elif child.is_file(follow_symlinks=False):
                    entries[rel] = {"type": "file", "size": child.stat(follow_symlinks=False).st_size,
                                    "sha256": sha256(child.path)}
                else:
                    entries[rel] = {"type": "other"}
            except OSError as e:
                raise CardError(f"cannot read {child.path}: {e}") from e

    visit(card, "")
    return entries, excluded


def is_card_volume(path):
    """Whether path is a volume mounted directly under /Volumes (not /, not a folder on a volume)."""
    real = os.path.realpath(path)
    return os.path.dirname(real) == VOLUMES and os.path.ismount(real)


def card_dir(path):
    if not path or not is_card_volume(path):
        raise UsageError(f"{path!r} is not a volume mounted at {VOLUMES}/<name>: set CARD to the card's path, "
                         "such as /Volumes/TANDEM")
    return Path(path)


def cmd_create(args):
    card = card_dir(args.card)
    out = Path(args.out)
    if out.exists() or out.is_symlink():
        raise UsageError(f"{out} exists; a manifest is never replaced (use a new name)")
    if not out.parent.is_dir():
        raise UsageError(f"{out.parent} is not a directory")
    entries, excluded = walk(card)
    files = [e for e in entries.values() if e["type"] == "file"]
    manifest = {"version": 1, "kind": "tandem-card-manifest", "card": str(card),
                "expected_changes": EXPECTED_CHANGES, "excluded": excluded, "entries": entries}
    fd = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, sort_keys=True)
        f.write("\n")
    return {"version": 1, "command": "create", "ok": True, "card": str(card), "out": str(out),
            "files": len(files), "dirs": sum(e["type"] == "dir" for e in entries.values()),
            "bytes": sum(e["size"] for e in files), "excluded": excluded,
            "expected_changes_present": any(is_expected_change(p) for p in entries)}


def load_manifest(path):
    try:
        manifest = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise UsageError(f"cannot read the manifest {path}: {e}") from e
    entries = manifest.get("entries") if isinstance(manifest, dict) else None
    if (not isinstance(manifest, dict) or manifest.get("version") != 1
            or manifest.get("kind") != "tandem-card-manifest" or not isinstance(entries, dict)
            or not all(isinstance(e, dict) and e.get("type") in ("file", "dir", "symlink", "other")
                       for e in entries.values())):
        raise UsageError(f"{path} is not a manifest written by card_manifest.py create")
    return entries


def cmd_compare(args):
    card = card_dir(args.card)
    before = {p: e for p, e in load_manifest(args.before).items() if not is_expected_change(p)}
    now_all, excluded = walk(card)
    now = {p: e for p, e in now_all.items() if not is_expected_change(p)}
    changed = [{"path": p, "before": before[p], "now": now[p]} for p in sorted(before.keys() & now.keys())
               if before[p] != now[p]]
    added = sorted(now.keys() - before.keys())
    removed = sorted(before.keys() - now.keys())
    saves = [{"path": p, **e} for p, e in sorted(now_all.items()) if is_expected_change(p) and e["type"] == "file"]
    return {"version": 1, "command": "compare", "ok": not (changed or added or removed), "card": str(card),
            "unchanged": len(before.keys() & now.keys()) - len(changed), "changed": changed, "added": added,
            "removed": removed, "expected_changes": EXPECTED_CHANGES, "saves": saves, "excluded": excluded}


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Record every file on the SD card with its SHA-256, then show what changed outside "
                    f"{EXPECTED_CHANGES} (docs/hardware-session-1.md). Read only.")
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("create", help="record the card (stage 4, after the content and the sentinel)")
    p.add_argument("--card", required=True, help="the mounted card, e.g. /Volumes/TANDEM")
    p.add_argument("--out", required=True, help="manifest to create (never overwritten)")
    p = sub.add_parser("compare", help="compare the card with a manifest (stage 8)")
    p.add_argument("--card", required=True, help="the mounted card")
    p.add_argument("--before", required=True, help="manifest written by create")
    args = parser.parse_args(argv)
    try:
        result = cmd_create(args) if args.command == "create" else cmd_compare(args)
    except UsageError as e:
        log(str(e))
        return 2
    except CardError as e:
        log(str(e))
        return 5
    json.dump(result, sys.stdout, indent=2)
    sys.stdout.write("\n")
    if args.command == "create":
        log(f"create: {result['files']} files, {result['dirs']} folders, {result['bytes']} bytes recorded in "
            f"{result['out']}; left out as macOS metadata: {', '.join(result['excluded']) or 'nothing'}")
        return 0
    for item in result["changed"]:
        log(f"CHANGED: {item['path']}")
    for path in result["added"]:
        log(f"ADDED: {path}")
    for path in result["removed"]:
        log(f"REMOVED: {path}")
    if not result["ok"]:
        return 1
    log(f"compare: OK, {result['unchanged']} entries unchanged; {len(result['saves'])} file(s) in "
        f"{EXPECTED_CHANGES} (listed, not judged)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

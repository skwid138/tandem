#!/usr/bin/env python3
"""Binds the SD card erase to the card the owner inserted (docs/hardware-session-1.md, stage 4).

  card_check.py identify --before BEFORE.plist --after AFTER.plist --out RECORD.json
  card_check.py check --disk /dev/diskN --target RECORD.json
  card_check.py volume --card /Volumes/NAME --target RECORD.json [--manifest MANIFEST.json]

identify  BEFORE and AFTER are `diskutil list -plist external physical`, saved
          by the owner with the card out, then in. Refuses, and records
          nothing, unless BEFORE lists no external physical disk and AFTER
          lists exactly one: the card. Then it reads `diskutil info -plist`
          for that disk and for the startup volume, and records the disk only
          if all of these hold:
          - macOS reports a whole disk with removable media, ejectable;
          - its bus is USB (a card reader) or Secure Digital; any other
            internal disk is refused;
          - its size is above 0 and at most 2 TiB (SDXC's ceiling);
          - it is not the startup disk or the physical store behind it.
          The record keeps the disk and every property in INFO_KEYS and
          LIST_KEYS that diskutil reported, and is never overwritten.
check     Just before the erase, chained as `check ... && diskutil eraseDisk
          ... "$DISK"`: --disk must be the recorded disk; a fresh `diskutil
          list -plist external physical` must list that disk and no other,
          with the same partitions; a fresh `diskutil info -plist` must give
          the same recorded properties; and the rules above must still hold.

volume    Before the Mac writes files to the card (stage 4's copy, and each
          later stage that changes the card): --card must be a volume mounted
          at /Volumes/<name>, on a FAT file system, whose whole disk is the only
          external physical disk attached, passes the rules above, and has the
          recorded device properties (an erase or a re-insertion may change
          its identifier, partitions and scheme, which are not compared).
          With --manifest (card_manifest.py create's record), the card must
          also hold the sentinel file recorded there, with the same SHA-256.

What this establishes: the disk being erased is the one whole disk that
appeared when the owner inserted the card, nothing else external was attached
then or is now, and none of its recorded properties changed in between.

What it can't establish: that the disk is an SD card. A USB flash drive or a
card in another USB reader reports the same properties (removable, ejectable,
USB, a few GB), and the media name is usually the reader's, not the card's
[I]. Two cards of the same model in the same reader can look identical until
their volume UUIDs differ. The owner reading the printed fields against the
card in hand, and unplugging every other removable storage, stay the
protections. A built-in SD slot that macOS reports as internal [S] is not in
the external listing at all: use a USB card reader.

Read only: it runs `diskutil info` and `diskutil list` and nothing else.

Exit codes: 0 the disk is the identified card (identify: recorded), 1 refused,
2 usage error (also an existing --out, or an unreadable record or saved
listing), 3 diskutil not found, 5 diskutil failed. JSON on stdout
("version": 1), messages on stderr. Stdlib only; run with python3 -I.
"""

import argparse
import hashlib
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

MAX_BYTES = 2 * 1024**4  # 2 TiB
BUSES = ("USB", "Secure Digital")
DISK_RE = re.compile(r"^/dev/disk\d+$")
VOLUMES = "/Volumes"
SENTINEL = "tandem-sentinel.txt"
# Device properties an erase or a re-insertion doesn't change: what the
# volume check compares with the record.
DEVICE_KEYS = ("MediaName", "IORegistryEntryName", "DeviceTreePath", "BusProtocol", "Internal", "RemovableMedia",
               "Removable", "Ejectable", "WholeDisk", "TotalSize", "Size", "DeviceBlockSize", "MediaType")

# What the record keeps, and where each key name is known from. Keys diskutil
# doesn't print are recorded as null, and must still be absent at check.
# - `diskutil info -plist`: DeviceIdentifier, DeviceNode, WholeDisk,
#   RemovableMedia, Removable, Ejectable, Internal, BusProtocol, MediaName,
#   TotalSize were read from the development Mac's own disk (2026-12-10,
#   test_card_check.py) [V there; I for a card reader]. Content, too in
#   bochoven's "gather info on local disks" gist (2015) [S]. Size,
#   DeviceBlockSize, MediaType, DeviceTreePath, IORegistryEntryName: [?] as
#   plist keys; a card reader's human-readable `diskutil info` shows Device
#   Block Size, Media Type and Device / Media Name (arwagner's gist, 2017)
#   [S]. None is required.
# - `diskutil list -plist`: AllDisksAndPartitions with DeviceIdentifier,
#   Content and Partitions (bochoven's gist) [S]; Size, VolumeName,
#   VolumeUUID, DiskUUID [?]. MountPoint is left out: it changes with
#   mounting, not with the card.
INFO_KEYS = ("DeviceIdentifier", "DeviceNode", "MediaName", "IORegistryEntryName", "DeviceTreePath", "BusProtocol",
             "Internal", "RemovableMedia", "Removable", "Ejectable", "WholeDisk", "TotalSize", "Size",
             "DeviceBlockSize", "MediaType", "Content")
LIST_KEYS = ("DeviceIdentifier", "Size", "Content")
PARTITION_KEYS = ("DeviceIdentifier", "Size", "Content", "VolumeName", "VolumeUUID", "DiskUUID")


class DiskutilMissing(Exception):
    pass


class DiskutilError(Exception):
    pass


class UsageError(Exception):
    pass


def log(msg):
    print(f"card_check: {msg}", file=sys.stderr)


def diskutil(*args):
    """A read-only diskutil verb's property list. Only `info` and `list` are ever passed."""
    tool = shutil.which("diskutil")
    if tool is None:
        raise DiskutilMissing("diskutil is not on PATH")
    try:
        out = subprocess.run([tool, *args], capture_output=True, check=False, timeout=60)
    except subprocess.TimeoutExpired as e:
        raise DiskutilError(f"diskutil {' '.join(args)} timed out") from e
    except OSError as e:
        raise DiskutilError(f"diskutil {' '.join(args)} could not run: {e}") from e
    if out.returncode != 0:
        raise DiskutilError(f"diskutil {' '.join(args)} failed: {out.stderr.decode(errors='replace').strip()}")
    try:
        return plistlib.loads(out.stdout)
    except (plistlib.InvalidFileException, ValueError) as e:
        raise DiskutilError(f"diskutil {' '.join(args)} printed no property list ({e})") from e


def jsonable(value):
    """Plist values as JSON: data as hex, dates as ISO text."""
    if isinstance(value, dict):
        return {str(k): jsonable(v) for k, v in value.items()}
    if isinstance(value, (list, tuple)):
        return [jsonable(v) for v in value]
    if isinstance(value, bytes):
        return value.hex()
    if hasattr(value, "isoformat"):
        return value.isoformat()
    return value


def whole_disk(identifier):
    """'disk0s2' -> 'disk0'."""
    m = re.match(r"^(disk\d+)", identifier or "")
    return m.group(1) if m else None


def startup_disks(root):
    """The whole disks behind the startup volume: its own and its APFS physical stores."""
    disks = {root.get("ParentWholeDisk")}
    for store in root.get("APFSPhysicalStores", []) or []:
        disks.add(whole_disk(store.get("APFSPhysicalStore")))
    return {d for d in disks if d}


def refusals_for(disk, info, root):
    reasons = []
    ident = info.get("DeviceIdentifier")
    if ident != disk.removeprefix("/dev/"):
        reasons.append(f"diskutil describes {ident!r}, not {disk}")
    if not info.get("WholeDisk"):
        reasons.append("not a whole disk")
    if not (info.get("RemovableMedia") or info.get("Removable")):
        reasons.append("not removable media")
    if not info.get("Ejectable"):
        reasons.append("not ejectable")
    bus = info.get("BusProtocol")
    if bus not in BUSES:
        reasons.append(f"bus {bus!r} is neither USB nor Secure Digital")
    if info.get("Internal") and bus != "Secure Digital":
        reasons.append("an internal disk that isn't an SD slot")
    size = info.get("TotalSize") or info.get("Size") or 0
    if not 0 < size <= MAX_BYTES:
        reasons.append(f"size {size} B is not that of an SD card (above 0, at most 2 TiB)")
    if ident in startup_disks(root):
        reasons.append("this is the startup disk")
    return reasons


def whole_disks(listing, source):
    """{identifier: entry} for the whole disks in `diskutil list -plist` output. Raises ValueError if it isn't one."""
    entries = listing.get("AllDisksAndPartitions") if isinstance(listing, dict) else None
    if not isinstance(entries, list):
        raise ValueError(f"{source} is not `diskutil list -plist` output (no AllDisksAndPartitions list)")
    disks = {}
    for e in entries:
        ident = e.get("DeviceIdentifier") if isinstance(e, dict) else None
        if not isinstance(ident, str) or not re.fullmatch(r"disk\d+", ident) or ident in disks:
            raise ValueError(f"{source}: an entry that isn't one whole disk ({ident!r})")
        disks[ident] = e
    return disks


def info_record(info):
    return {k: jsonable(info.get(k)) for k in INFO_KEYS}


def list_record(entry):
    record = {k: jsonable(entry.get(k)) for k in LIST_KEYS}
    parts = entry.get("Partitions") or []
    record["Partitions"] = [{k: jsonable(p.get(k)) for k in PARTITION_KEYS} for p in parts if isinstance(p, dict)]
    return record


def differences(then, now, where):
    """Readable lines for every recorded key whose value changed."""
    return [f"{where} {key} was {then.get(key)!r} at identify, now {now.get(key)!r}"
            for key in sorted(set(then) | set(now)) if then.get(key) != now.get(key)]


def summary(disk, info, entry):
    size = info.get("TotalSize") or info.get("Size") or 0
    parts = list_record(entry)["Partitions"] if entry is not None else []
    return {
        "disk": disk,
        "media_name": jsonable(info.get("MediaName")),
        "bus": jsonable(info.get("BusProtocol")),
        "internal": jsonable(info.get("Internal")),
        "removable": bool(info.get("RemovableMedia") or info.get("Removable")),
        "ejectable": jsonable(info.get("Ejectable")),
        "whole_disk": jsonable(info.get("WholeDisk")),
        "size_bytes": jsonable(size),
        "size_gb": round(size / 1e9, 1) if isinstance(size, int) else None,
        "partitions": [{"id": p["DeviceIdentifier"], "content": p["Content"], "volume_name": p["VolumeName"],
                        "size_bytes": p["Size"]} for p in parts],
    }


def load_listing(path, option):
    try:
        with open(path, "rb") as f:
            listing = plistlib.load(f)
        return whole_disks(listing, option)
    except (OSError, plistlib.InvalidFileException, ValueError) as e:
        raise UsageError(f"{option} {path}: {e}") from e


def cmd_identify(args):
    out = Path(args.out)
    if out.exists() or out.is_symlink():
        raise UsageError(f"{out} exists; a card record is never replaced (use a new name)")
    if not out.parent.is_dir():
        raise UsageError(f"{out.parent} is not a directory")
    before = load_listing(args.before, "--before")
    after = load_listing(args.after, "--after")
    new = sorted(set(after) - set(before))
    result = {"version": 1, "command": "identify", "ok": False, "refusals": [],
              "before": sorted(before), "after": sorted(after)}
    if before:
        result["refusals"].append(
            f"external physical disks were attached before the card went in ({', '.join(sorted(before))}): "
            "disconnect every other removable storage and start again with the card out")
    if len(new) != 1:
        result["refusals"].append(
            f"{len(new)} new external physical disk(s) after the card went in ({', '.join(new) or 'none'}); "
            "exactly one is needed")
    if result["refusals"]:
        return result
    disk = "/dev/" + new[0]
    info = diskutil("info", "-plist", disk)
    root = diskutil("info", "-plist", "/")
    reasons = refusals_for(disk, info, root)
    result.update(summary(disk, info, after[new[0]]))
    result.update({"ok": not reasons, "refusals": reasons, "info": info_record(info),
                   "list": list_record(after[new[0]])})
    if not reasons:
        try:
            fd = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        except FileExistsError as e:
            raise UsageError(f"{out} appeared while diskutil was read; a card record is never replaced") from e
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(result, f, indent=2)
            f.write("\n")
    return result


def load_target(path):
    try:
        record = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise UsageError(f"cannot read the card record {path}: {e}") from e
    if (not isinstance(record, dict) or record.get("version") != 1 or record.get("command") != "identify"
            or record.get("ok") is not True or not isinstance(record.get("disk"), str)
            or not DISK_RE.match(record["disk"]) or not isinstance(record.get("info"), dict)
            or set(record["info"]) != set(INFO_KEYS) or not isinstance(record.get("list"), dict)
            or not isinstance(record["list"].get("Partitions"), list)):
        raise UsageError(f"{path} is not a card record written by identify")
    return record


def cmd_check(args):
    record = load_target(args.target)
    result = {"version": 1, "command": "check", "ok": False, "disk": args.disk, "refusals": []}
    if args.disk != record["disk"]:
        result["refusals"].append(f"{args.disk} is not the recorded disk {record['disk']}")
        return result
    ident = args.disk.removeprefix("/dev/")
    try:
        now = whole_disks(diskutil("list", "-plist", "external", "physical"), "diskutil list")
    except ValueError as e:
        raise DiskutilError(str(e)) from e
    info = diskutil("info", "-plist", args.disk)
    root = diskutil("info", "-plist", "/")
    reasons = []
    if set(now) != {ident}:
        reasons.append(f"external physical disks now: {', '.join(sorted(now)) or 'none'}; only {ident} may be attached")
    if ident in now:
        reasons += differences(record["list"], list_record(now[ident]), "listing")
    reasons += differences(record["info"], info_record(info), "info")
    reasons += refusals_for(args.disk, info, root)
    result.update(summary(args.disk, info, now.get(ident)))
    result.update({"ok": not reasons, "refusals": reasons})
    return result


def is_fat(volume):
    """Whether `diskutil info -plist` describes a FAT volume (FAT12/16/32, not
    exFAT, which the device's FatFs can't mount: FF_FS_EXFAT 0). The plist key
    names are [?] for a card reader: FilesystemType "msdos", or a personality
    or name with FAT in it and not exFAT. None present refuses."""
    if volume.get("FilesystemType") == "msdos":
        return True
    names = [volume.get(k) for k in ("FilesystemPersonality", "FilesystemName", "FilesystemUserVisibleName")]
    names = [n.upper() for n in names if isinstance(n, str)]
    return any("FAT" in n for n in names) and not any("EXFAT" in n for n in names)


def sentinel_digest(manifest_path):
    """The sentinel's SHA-256 in a card_manifest.py manifest (entries keyed by path)."""
    try:
        manifest = json.loads(Path(manifest_path).read_text(encoding="utf-8"))
        if manifest.get("kind") != "tandem-card-manifest" or not isinstance(manifest.get("entries"), dict):
            raise ValueError("not a manifest written by card_manifest.py create")
        entry = manifest["entries"].get(SENTINEL)
    except (OSError, ValueError, AttributeError) as e:
        raise UsageError(f"cannot read the card manifest {manifest_path}: {e}") from e
    if not isinstance(entry, dict) or not isinstance(entry.get("sha256"), str):  # only files have one
        raise UsageError(f"{manifest_path} records no {SENTINEL}")
    return entry["sha256"]


def cmd_volume(args):
    record = load_target(args.target)
    want_sentinel = sentinel_digest(args.manifest) if args.manifest else None
    card = os.path.realpath(args.card)
    result = {"version": 1, "command": "volume", "ok": False, "card": args.card, "refusals": []}
    if os.path.dirname(card) != VOLUMES or not os.path.ismount(card):
        raise UsageError(f"{args.card!r} is not a volume mounted at {VOLUMES}/<name>: set CARD to the card's path, "
                         "such as /Volumes/TANDEM")
    volume = diskutil("info", "-plist", card)
    parent = volume.get("ParentWholeDisk")
    if not isinstance(parent, str) or not re.fullmatch(r"disk\d+", parent):
        result["refusals"].append(f"diskutil names no whole disk behind {card}")
        return result
    disk = "/dev/" + parent
    try:
        now = whole_disks(diskutil("list", "-plist", "external", "physical"), "diskutil list")
    except ValueError as e:
        raise DiskutilError(str(e)) from e
    info = diskutil("info", "-plist", disk)
    root = diskutil("info", "-plist", "/")
    reasons = []
    if volume.get("MountPoint") != card:
        reasons.append(f"diskutil reports the volume mounted at {volume.get('MountPoint')!r}, not {card}")
    if not is_fat(volume):
        reasons.append("not a FAT file system (stage 4, step 3)")
    if set(now) != {parent}:
        reasons.append(f"external physical disks now: {', '.join(sorted(now)) or 'none'}; only {parent} may be "
                       "attached")
    reasons += differences({k: record["info"].get(k) for k in DEVICE_KEYS},
                           {k: jsonable(info.get(k)) for k in DEVICE_KEYS}, "info")
    reasons += refusals_for(disk, info, root)
    if want_sentinel is not None:
        try:
            with open(os.path.join(card, SENTINEL), "rb") as f:
                got = hashlib.sha256(f.read()).hexdigest()
        except OSError:
            got = None
        if got != want_sentinel:
            reasons.append(f"the card's {SENTINEL} is {'missing' if got is None else 'not the recorded one'}")
    result.update(summary(disk, info, now.get(parent)))
    result.update({"ok": not reasons, "refusals": reasons})
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Bind an SD card erase to the card the owner inserted (docs/hardware-session-1.md, stage 4). "
                    "It can't tell an SD card from a USB flash drive: read the printed fields against the card in "
                    "your hand, and unplug every other removable storage.")
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("identify", help="record the one disk that appeared when the card went in")
    p.add_argument("--before", required=True, help="`diskutil list -plist external physical`, card out")
    p.add_argument("--after", required=True, help="the same, card in")
    p.add_argument("--out", required=True, help="card record to create (never overwritten)")
    p = sub.add_parser("check", help="confirm a disk is the recorded card, unchanged (before the erase)")
    p.add_argument("--disk", required=True, help="the whole disk to erase, e.g. /dev/disk4")
    p.add_argument("--target", required=True, help="card record written by identify")
    p = sub.add_parser("volume", help="confirm a mounted volume is on the recorded card (before writing files)")
    p.add_argument("--card", required=True, help="the mounted card, e.g. /Volumes/TANDEM")
    p.add_argument("--target", required=True, help="card record written by identify")
    p.add_argument("--manifest", help="card_manifest.py create's record: the sentinel must match it")
    args = parser.parse_args(argv)

    try:
        if args.command == "check" and not DISK_RE.match(args.disk):
            raise UsageError(f"{args.disk!r} is not a whole-disk node such as /dev/disk4")
        commands = {"identify": cmd_identify, "check": cmd_check, "volume": cmd_volume}
        result = commands[args.command](args)
    except UsageError as e:
        log(str(e))
        return 2
    except DiskutilMissing as e:
        log(f"diskutil not found ({e})")
        return 3
    except DiskutilError as e:
        log(str(e))
        return 5
    json.dump(result, sys.stdout, indent=2)
    sys.stdout.write("\n")
    for reason in result["refusals"]:
        log(f"REFUSED: {reason}")
    if not result["ok"]:
        return 1
    parts = ", ".join(f"{p['id']} {p['content']} {p['volume_name']!r}" for p in result["partitions"]) or "none"
    log(f"{args.command}: OK, {result['disk']}: {result['media_name']}, {result['size_gb']} GB on {result['bus']}; "
        f"partitions: {parts}. Check that against the card in your hand.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

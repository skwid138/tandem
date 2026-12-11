#!/usr/bin/env python3
"""Checks that a disk is a removable SD card before it is erased (docs/hardware-session-1.md, stage 4).

  card_check.py --disk /dev/diskN

Reads `diskutil info -plist` for the disk and for the startup volume, prints
what identifies the disk (media name, bus, internal, removable, ejectable,
size) as JSON, and passes only if all of these hold:

- the node names a whole disk (/dev/disk<N>, not a partition);
- macOS reports it as a whole disk with removable media, ejectable;
- its bus is USB (a card reader) or Secure Digital (a built-in slot, which
  macOS may report as internal [I]); any other internal disk is refused;
- its size is above 0 and at most 2 TiB (SDXC's ceiling);
- it is not the startup disk or the physical store behind it.

Read only: it never changes a disk. The owner still reads the printed fields
before erasing; the check only refuses the obvious wrong disks.

Exit codes: 0 looks like an SD card, 1 refused, 2 usage error, 3 diskutil
not found, 5 diskutil failed. JSON on stdout ("version": 1), messages on
stderr. Stdlib only; run with python3 -I.
"""

import argparse
import json
import plistlib
import re
import shutil
import subprocess
import sys

MAX_BYTES = 2 * 1024**4  # 2 TiB
BUSES = ("USB", "Secure Digital")


class DiskutilError(Exception):
    pass


def diskutil_info(target):
    tool = shutil.which("diskutil") or "/usr/sbin/diskutil"
    try:
        out = subprocess.run([tool, "info", "-plist", target], capture_output=True, check=False, timeout=60)
    except FileNotFoundError as e:
        raise FileNotFoundError(tool) from e
    except subprocess.TimeoutExpired as e:
        raise DiskutilError(f"diskutil info {target} timed out") from e
    if out.returncode != 0:
        raise DiskutilError(f"diskutil info {target} failed: {out.stderr.decode(errors='replace').strip()}")
    return plistlib.loads(out.stdout)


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


def main(argv=None):
    parser = argparse.ArgumentParser(description="Check that a disk is a removable SD card before erasing it.")
    parser.add_argument("--disk", required=True, help="the whole disk, e.g. /dev/disk4")
    # For the tests: plists to use instead of running diskutil.
    parser.add_argument("--disk-plist", help=argparse.SUPPRESS)
    parser.add_argument("--root-plist", help=argparse.SUPPRESS)
    args = parser.parse_args(argv)

    if not re.match(r"^/dev/disk\d+$", args.disk):
        print(f"card_check: {args.disk!r} is not a whole-disk node such as /dev/disk4", file=sys.stderr)
        return 2
    try:
        if args.disk_plist and args.root_plist:
            with open(args.disk_plist, "rb") as f:
                info = plistlib.load(f)
            with open(args.root_plist, "rb") as f:
                root = plistlib.load(f)
        else:
            info = diskutil_info(args.disk)
            root = diskutil_info("/")
    except FileNotFoundError as e:
        print(f"card_check: diskutil not found ({e})", file=sys.stderr)
        return 3
    except (DiskutilError, plistlib.InvalidFileException, OSError) as e:
        print(f"card_check: {e}", file=sys.stderr)
        return 5
    reasons = refusals_for(args.disk, info, root)
    size = info.get("TotalSize") or info.get("Size") or 0
    result = {
        "version": 1,
        "ok": not reasons,
        "disk": args.disk,
        "media_name": info.get("MediaName"),
        "bus": info.get("BusProtocol"),
        "internal": info.get("Internal"),
        "removable": bool(info.get("RemovableMedia") or info.get("Removable")),
        "ejectable": info.get("Ejectable"),
        "whole_disk": info.get("WholeDisk"),
        "size_bytes": size,
        "size_gb": round(size / 1e9, 1),
        "refusals": reasons,
    }
    json.dump(result, sys.stdout, indent=2)
    sys.stdout.write("\n")
    for reason in reasons:
        print(f"card_check: REFUSED: {reason}", file=sys.stderr)
    if not reasons:
        print(f"card_check: {args.disk} looks like an SD card: {result['media_name']}, "
              f"{result['size_gb']} GB on {result['bus']}. Check that against the card in your hand.", file=sys.stderr)
    return 1 if reasons else 0


if __name__ == "__main__":
    sys.exit(main())

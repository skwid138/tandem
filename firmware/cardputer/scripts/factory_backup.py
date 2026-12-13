#!/usr/bin/env python3
"""Factory flash backup evidence for hardware sessions (docs/hardware-session-1.md).

The owner decided (2026-12-12) that a verified full 8 MiB read of a new
device's flash is a prerequisite to its first flash write. This script turns
that into a gate:

  verify   Run once, in stage 1, right after `esptool read-flash 0 ALL
           <image>`, with the device still in download mode. Refuses, and
           records nothing, unless:
           - the image is a regular file of exactly 8,388,608 bytes;
           - its partition-table sector (0x8000-0x8FFF) is byte for byte the
             one identify read from the target (the target record's
             partition_table_sha256). That catches a read of a device with
             another table (a provisioned one, or this one after a write that
             changed its table). It is not the device binding: every new ADV
             has the same factory table. verify-flash is;
           - none of the target record, the image and the record is inside
             a git work tree, where `git worktree remove` or `git clean -x`
             would delete them silently with the rest of the ignored files.
             Every folder a path passes through counts, with symbolic links
             resolved (git_work_tree), so no link can lead into a checkout;
           - esptool is v5.4.0, whose output this parses;
           - the device on the port is still the recorded target (the device
             gate's check: one MAC equal to the record's, on no deny list);
           - `esptool verify-flash 0x0 <image>` reports "Verification
             successful (digest matched)": the chip computes an MD5 of its own
             flash and esptool compares it with the file's, a path
             independent of the read's data transfer;
           - the image is unchanged after the verification.
           Then the image is made read-only and the backup record is created.
           The record binds the target (its MAC and the SHA-256 of the target
           record's exact bytes) to the image (its length and SHA-256) and to
           the verification. It is never replaced, and appears whole or not
           at all.

  require  Before every flash write, chained as `require ... && esptool
           write-flash ...`. Reads files only; never the device. Refuses
           unless none of the three files is inside a git work tree (checked
           as verify does, for each file wherever it is: a later session's
           copy of the target record, session 1's image and record), and the
           record exists, is complete and well formed, says the verification
           succeeded on the device it names, names the target in the target
           record (MAC, and the record's exact bytes: a target record replaced
           or edited since doesn't match), and the image still has the
           recorded length, SHA-256 and partition-table sector.

  outside  Before anything is written to a folder: the runbook's check of
           the evidence root and of the second copy's folder. Refuses unless
           each path given is outside every git work tree, by the same rule
           as verify and require. Reads nothing but the folders' names and
           links; the folders need not exist yet. It doesn't run git, so a
           checkout git won't open (another owner's, say) still counts.
           Absolute paths only (a usage error otherwise), and no options:
           an argument that looks like one is a usage error too.

What the checks protect against: mistakes and failures. A read or a
verification that failed, the wrong device, a missing, truncated, modified or
replaced file, a stale or mismatched record, evidence that git could delete.
Not against deliberate fabrication: nothing is signed, and anyone who can write
the evidence folder can make an image, a target record and a backup record
that agree, without a device. The operator and the Mac are trusted; the
records show consistency and what verify saw, not authenticity.

What the backup holds: the 8 MiB of flash at 0x0, as this device's flash read
back on the day. It does not hold the eFuses (base MAC, chip and flash
configuration, security settings, calibration), which live in the chip, nor
the flash chip's status register (its Quad Enable bit), nor the SD card.
Writing it back would be an exact-device restoration: a separate operation the
owner approves on its own, which this script never performs and the session-1
runbook doesn't authorize. Going back to M5Stack's published factory demo is a
different thing (the runbook's recovery path).

Output: JSON on stdout ("version": 1), messages on stderr. Exit codes:
0 verified and recorded (verify), evidence complete (require) or every path
outside (outside), 1 refused,
2 usage error, 3 esptool not found, 4 a file couldn't be read or written
(nothing recorded), 5 esptool failed (no device in download mode on that
port, a read error).

Stdlib only. Run with python3 -I.
"""

import argparse
import datetime
import hashlib
import json
import os
import re
import stat
import subprocess
import sys
from pathlib import Path

# python3 -I leaves the script's own directory off sys.path. The gate is the
# sibling file in this directory of the repository, not an installed module.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import device_gate  # noqa: E402

FLASH_BYTES = device_gate.FLASH_BYTES  # 8 MiB, the ADV's ESP32-S3FN8
TABLE_START = device_gate.PARTITION_TABLE_OFFSET
TABLE_END = TABLE_START + device_gate.PARTITION_TABLE_SIZE
# esptool v5.4.0, cmds.py verify_flash: printed once per verified region when
# the chip's MD5 of its flash equals the file's. Anything else is not success.
VERIFY_OK = "Verification successful (digest matched)."
VERIFY_FAILED = "Verification failed"
RECORD_COMMAND = "factory-backup"
VERIFY_METHOD = "esptool verify-flash 0x0: the chip's MD5 of its flash compared with the image's"
ESPTOOL_VERSION = "5.4.0"  # the pinned tool-esptool 2.50400.0; its output is what this parses
IMAGE_HOLDS = "the 8 MiB of flash from 0x0; not the eFuses, not the flash status register, not the SD card"
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
HASH_CHUNK = 1 << 20


class UsageError(Exception):
    pass


def log(msg):
    print(f"factory_backup: {msg}", file=sys.stderr)


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def image_facts(path):
    """(facts, problems) for the backup image at `path`: its length, SHA-256 and table sector's SHA-256."""
    try:
        st = os.lstat(path)
    except OSError as e:
        return None, [f"the backup image {path} can't be read: {e.strerror or e}"]
    if stat.S_ISLNK(st.st_mode) or not stat.S_ISREG(st.st_mode):
        return None, [f"the backup image {path} is not a regular file"]
    if st.st_size != FLASH_BYTES:
        return None, [f"the backup image is {st.st_size} bytes, not {FLASH_BYTES} (the whole 8 MiB flash)"]
    digest = hashlib.sha256()
    table = bytearray()
    size = 0
    try:
        with open(path, "rb") as f:
            while chunk := f.read(HASH_CHUNK):
                if size < TABLE_END and size + len(chunk) > TABLE_START:
                    table += chunk[max(0, TABLE_START - size):TABLE_END - size]
                digest.update(chunk)
                size += len(chunk)
    except OSError as e:
        return None, [f"the backup image {path} can't be read: {e.strerror or e}"]
    if size != FLASH_BYTES:
        return None, [f"the backup image changed while it was read ({size} bytes)"]
    return {"file": os.path.basename(path), "bytes": size, "sha256": digest.hexdigest(),
            "partition_table_sha256": sha256_bytes(bytes(table))}, []


def load_target(path):
    """(mac, partition_table_sha256, sha256 of the record's bytes) of a target record written by identify.

    The file is read once, so the MAC, the table digest and the record's digest all come from the same bytes.
    """
    try:
        raw = Path(path).read_bytes()
        record = json.loads(raw)
    except (OSError, ValueError) as e:
        raise device_gate.UsageError(f"cannot read the target record {path}: {e}") from e
    mac = device_gate.target_mac(record, path)  # raises device_gate.UsageError unless identify wrote it
    table = record.get("device", {}).get("partition_table_sha256") if isinstance(record.get("device"), dict) else None
    if not isinstance(table, str) or not SHA256_RE.match(table):
        raise device_gate.UsageError(f"{path} has no partition_table_sha256: not a target record identify wrote")
    return mac, table, sha256_bytes(raw)


def git_work_tree(path):
    """A git work tree (a folder holding a `.git` file or folder) that `path` depends on, or None.

    Every folder the path passes through counts, as the system resolves it: each leading part of the
    path (from the current folder if it is relative, and before any `..` is collapsed) with its
    symbolic links resolved, and that folder's parents. So a link anywhere (the evidence root, a
    parent folder, the file itself) can't lead from a path that looks external into a checkout, where
    `git worktree remove` or `git clean -x` deletes the files; and a path that runs through a
    checkout to files elsewhere, which stops working when that checkout goes, is refused too.

    Not seen: a work tree whose `.git` lives elsewhere (GIT_DIR, core.worktree, a bare repository
    managing a home folder). os.path.exists, not Path.exists: the same answer on every Python version
    for a folder that can't be searched (then nothing below it can be read either).
    """
    parts = Path(path if os.path.isabs(path) else os.path.join(os.getcwd(), path)).parts
    for i in range(1, len(parts) + 1):
        place = Path(os.path.realpath(Path(*parts[:i])))
        for folder in (place, *place.parents):  # place itself matters only for a folder: a file has no .git
            if os.path.exists(folder / ".git"):
                return folder
    return None


def location_problems(evidence):
    """Why the files in `evidence` ((what, path) pairs) can't be trusted to stay: inside a git work tree."""
    problems = []
    for what, path in evidence:
        tree = git_work_tree(path)
        if tree:
            problems.append(f"the {what} {path} is inside the git work tree {tree}: git worktree remove or git "
                            "clean -x would delete it with the other ignored files. Keep the evidence outside "
                            "any checkout")
    return problems


def esptool_version(esptool):
    """The version `esptool version` prints (offline: it opens no port), or None."""
    try:
        out = subprocess.run([str(esptool), "version"], capture_output=True, text=True, timeout=60, check=False)
    except (OSError, subprocess.TimeoutExpired):
        return None
    m = re.search(r"^esptool v(\S+)$", out.stdout, re.M)
    return m.group(1) if out.returncode == 0 and m else None


def write_once(out, record):
    """Create `out` holding `record`, read-only, whole or not at all; never replace it."""
    tmp = out.with_name(f".{out.name}.{os.getpid()}.tmp")
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(record, f, indent=2)
            f.write("\n")
            f.flush()
            os.fsync(f.fileno())
        os.chmod(tmp, 0o400)
        try:
            os.link(tmp, out)  # fails if `out` exists: a record is never replaced
        except FileExistsError as e:
            raise UsageError(f"{out} appeared during the verification; a backup record is never replaced") from e
    finally:
        os.unlink(tmp)


def cmd_verify(args, deny):
    out = Path(args.out)
    if out.exists() or out.is_symlink():
        raise UsageError(f"{out} exists; a backup record is never replaced")
    if not out.parent.is_dir():
        raise UsageError(f"{out.parent} is not a directory")
    mac, target_table, target_sha = load_target(args.target)
    result = {"version": 1, "command": "verify", "ok": False, "refusals": []}
    image, problems = image_facts(args.image)
    if not problems and image["partition_table_sha256"] != target_table:
        problems.append("the image's partition table (0x8000) is not the one identify read from the target: "
                        "a read of a device with another table, or of this one after a write that changed it")
    problems += location_problems((("target record", args.target), ("backup image", args.image),
                                   ("backup record", out)))
    if problems:
        result["refusals"] = problems
        return result
    version = esptool_version(args.esptool)
    if version != ESPTOOL_VERSION:
        result["refusals"] = [f"{args.esptool} reports esptool {version or 'no version'}, not {ESPTOOL_VERSION}, "
                              "whose output this check parses"]
        return result
    facts, reasons = device_gate.check_target(args.esptool, args.port, mac, deny)
    result["device"] = facts
    if reasons:
        result["refusals"] = reasons
        return result
    try:
        text = device_gate.run_esptool(args.esptool, args.port, [
            "verify-flash", "--flash-mode", "keep", "--flash-freq", "keep", "--flash-size", "keep",
            "0x0", str(args.image)], timeout=600)
    except device_gate.EsptoolError as e:
        if VERIFY_FAILED not in str(e):
            raise
        result["refusals"] = ["verify-flash: the device's flash doesn't match the image: read it again"]
        return result
    if text.count(VERIFY_OK) != 1:
        result["refusals"] = [f"verify-flash exited 0 without printing {VERIFY_OK!r}: not counted as verified"]
        return result
    after, problems = image_facts(args.image)
    if problems or after != image:
        result["refusals"] = problems or ["the image changed during the verification"]
        return result
    os.chmod(args.image, 0o400)
    record = {
        "version": 1,
        "command": RECORD_COMMAND,
        "ok": True,
        "mac": mac,
        "target_record_sha256": target_sha,
        "image": image,
        "image_holds": IMAGE_HOLDS,
        "verification": {
            "method": VERIFY_METHOD,
            "result": VERIFY_OK,
            "esptool": {"path": os.path.realpath(args.esptool), "version": version},
            # What the device reported when the backup was verified: not part of the image.
            "device_at_verification": facts,
        },
        "created_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    }
    write_once(out, record)
    return record


def record_problems(record):
    """Why `record` is not a complete backup record ([] if it is)."""
    if not isinstance(record, dict):
        return ["the backup record is not a JSON object"]
    problems = []
    if type(record.get("version")) is not int or record["version"] != 1 or record.get("command") != RECORD_COMMAND:
        problems.append("not a backup record written by factory_backup.py verify")
    if record.get("ok") is not True:
        problems.append("the record doesn't say the backup was verified")
    if not isinstance(record.get("mac"), str) or not device_gate.MAC_RE.match(record["mac"]):
        problems.append("the record names no target MAC")
    if not isinstance(record.get("target_record_sha256"), str) or not SHA256_RE.match(record["target_record_sha256"]):
        problems.append("the record has no target record digest")
    image = record.get("image")
    if not isinstance(image, dict):
        problems.append("the record has no image")
    else:
        if type(image.get("bytes")) is not int or image["bytes"] != FLASH_BYTES:
            problems.append(f"the record's image length is not {FLASH_BYTES}")
        for key in ("sha256", "partition_table_sha256"):
            if not isinstance(image.get(key), str) or not SHA256_RE.match(image[key]):
                problems.append(f"the record has no image {key}")
    verification = record.get("verification")
    if (not isinstance(verification, dict) or verification.get("result") != VERIFY_OK
            or verification.get("method") != VERIFY_METHOD):
        problems.append("the record has no successful verification")
    else:
        device = verification.get("device_at_verification")
        if not isinstance(device, dict) or device.get("macs") != [record.get("mac")]:
            problems.append("the record's verification was not of the device it names")
    return problems


def cmd_require(args):
    result = {"version": 1, "command": "require", "ok": False, "refusals": []}
    # All three files, wherever they are: a later session's target record is a copy in its own folder,
    # while BK points the image and the record at session 1's. Checked first, before their contents.
    problems = location_problems((("target record", args.target), ("backup image", args.image),
                                  ("backup record", args.record)))
    if problems:
        result["refusals"] = problems
        return result
    try:
        record = json.loads(Path(args.record).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        result["refusals"] = [f"no readable backup record at {args.record}: {e}"]
        return result
    problems = record_problems(record)
    if problems:
        result["refusals"] = problems
        return result
    try:
        mac, target_table, target_sha = load_target(args.target)
    except device_gate.UsageError as e:
        result["refusals"] = [str(e)]
        return result
    if record["mac"] != mac:
        problems.append("the backup record is for another device than the target record")
    if record["target_record_sha256"] != target_sha:
        problems.append("the target record is not the one the backup was verified against (replaced or edited)")
    if record["image"]["partition_table_sha256"] != target_table:
        problems.append("the record's partition table is not the target's")
    image, image_problems = image_facts(args.image)
    problems += image_problems
    if image and image["sha256"] != record["image"]["sha256"]:
        problems.append("the backup image's SHA-256 is not the recorded one: modified or replaced")
    if image and image["partition_table_sha256"] != record["image"]["partition_table_sha256"]:
        problems.append("the backup image's partition table is not the recorded one")
    if problems:
        result["refusals"] = problems
        return result
    result.update(ok=True, mac=mac, image=image, verified_utc=record.get("created_utc"))
    return result


def cmd_outside(args):
    result = {"version": 1, "command": "outside", "ok": False, "refusals": []}
    result["refusals"] = location_problems(("folder", path) for path in args.paths)
    result["ok"] = not result["refusals"]
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Factory flash backup evidence: verify once, then require before every write "
                    "(docs/hardware-session-1.md).")
    sub = parser.add_subparsers(dest="command", required=True)
    v = sub.add_parser("verify", help="verify the image against the device and create the backup record (stage 1)")
    v.add_argument("--port", required=True, help="serial port of the device in download mode")
    v.add_argument("--esptool", default=str(device_gate.default_esptool()),
                   help="esptool executable (default: as device_gate.py)")
    v.add_argument("--deny-mac-file", action="append", default=[],
                   help="file of MACs that must never be written to, one per line (repeatable)")
    v.add_argument("--target", required=True, help="target record written by device_gate.py identify")
    v.add_argument("--image", required=True, help="the full flash read (8 MiB)")
    v.add_argument("--out", required=True, help="backup record to create (never overwritten)")
    r = sub.add_parser("require", help="refuse unless the backup evidence is complete (before every write)")
    r.add_argument("--target", required=True, help="target record written by device_gate.py identify")
    r.add_argument("--image", required=True, help="the full flash read (8 MiB)")
    r.add_argument("--record", required=True, help="backup record written by verify")
    # No -h here: argparse would print help and exit 0 for a path starting with -h, checking nothing.
    o = sub.add_parser("outside", add_help=False,
                       help="refuse unless every path is outside any git work tree (before writing there)")
    o.add_argument("paths", nargs="+", metavar="PATH", help="a folder evidence will be written to")
    args = parser.parse_args(argv)

    try:
        if args.command == "verify":
            # An unset shell variable gives --port "". Never let esptool go
            # looking for a device on its own.
            if not args.port or not os.path.exists(args.port):
                raise UsageError(f"port {args.port!r} does not exist: set PORT to the device's port")
            if not os.access(args.esptool, os.X_OK):
                log(f"esptool not found or not executable: {args.esptool}")
                return 3
            deny = set()
            for path in args.deny_mac_file:
                deny |= device_gate.load_mac_list(path)
            result = cmd_verify(args, deny)
        elif args.command == "outside":
            # A relative path would be judged from wherever the shell happens to be.
            for path in args.paths:
                if not os.path.isabs(path):
                    raise UsageError(f"outside takes absolute paths only, not {path!r}")
            result = cmd_outside(args)
        else:
            result = cmd_require(args)
    except (UsageError, device_gate.UsageError) as e:
        log(str(e))
        return 2
    except device_gate.EsptoolError as e:
        log(str(e))
        log("is the device in download mode on that port? Nothing was recorded.")
        return 5
    except OSError as e:
        log(f"a file couldn't be read or written: {e}. Nothing was recorded.")
        return 4
    json.dump(result, sys.stdout, indent=2)
    sys.stdout.write("\n")
    if result["ok"] and args.command == "outside":
        log(f"outside: OK, {len(args.paths)} path(s) outside any git work tree")
        return 0
    if result["ok"]:
        image = result["image"]
        log(f"{args.command}: OK, {image['bytes']} bytes, sha256 {image['sha256']}, target {result['mac']}")
        return 0
    for reason in result["refusals"]:
        log(f"REFUSED: {reason}")
    return 1


if __name__ == "__main__":
    sys.exit(main())

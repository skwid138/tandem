#!/usr/bin/env python3
"""Wrong-device gate for hardware sessions (docs/hardware-session-1.md).

Talks to the device in ROM download mode on one serial port, with read-only
esptool commands only, and refuses unless it is the intended target:

  identify  First contact, before anything is written. Records the target:
            chip, MAC, flash size and ID, security state, flash status
            register. Refuses (and records nothing) unless the chip is an
            ESP32-S3 with exactly one MAC, 8 MB of flash, secure boot and
            flash encryption off, the MAC on no deny list, and a partition
            table with no filesystem partition (FAT, SPIFFS, LittleFS). A
            new Cardputer ADV's factory layout has none; the lab device's
            MeshCore identity lives in one. That refuses a provisioned device
            taken for the new one. An erased table proves nothing about the
            rest of the flash, so it refuses that too unless
            --accept-erased-table says the device is known to be blank.
  check     Before every write, chained as `check ... && esptool write-flash
            ...`: the same reads again, and the MAC must equal the recorded
            target's. The partition table is not checked here, because the
            game's own layout has a SPIFFS partition.

Every esptool call uses --before no-reset and --after no-reset, so esptool
never runs its reset sequence; a device that is running firmware should not
answer, and only one the owner put into download mode by hand can. Whether
merely opening the port (macOS asserts DTR and RTS on open) can reset a
running chip through its USB-Serial/JTAG controller is not established [I]:
unplugging every other device stays the first protection.

Output: JSON on stdout ("version": 1), messages on stderr. Exit codes:
0 the device is the target (identify: recorded), 1 refused, 2 usage error,
3 esptool not found, 5 esptool failed (no device in download mode on that
port, another chip, a read error).

The checks run at fixed points: each esptool call is its own connection, so
a device swapped between this gate and the write is not excluded. Unplug
every other Cardputer during a session (docs/hardware-session-1.md).

Stdlib only. Run with python3 -I.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
DEFAULT_ESPTOOL = REPO_ROOT / ".cache" / "platformio" / "packages" / "tool-esptool" / "esptool"

EXPECTED_CHIP = "ESP32-S3"
EXPECTED_FLASH_SIZE = "8MB"
PARTITION_TABLE_OFFSET = 0x8000
PARTITION_TABLE_SIZE = 0x1000
# ESP-IDF partition data subtypes that hold a filesystem.
FILESYSTEM_SUBTYPES = {0x81: "fat", 0x82: "spiffs", 0x83: "littlefs"}
# JEDEC manufacturer ID of GigaDevice, the ADV's flash maker per the lab's
# records. Its Quad Enable bit is status register 2 bit 1: bit 9 of the
# two-byte value esptool reads.
GIGADEVICE = "c8"
QE_BIT = 1 << 9

MAC_RE = re.compile(r"^[0-9a-f]{2}(:[0-9a-f]{2}){5}$")


class EsptoolError(Exception):
    pass


class UsageError(Exception):
    pass


def log(msg):
    print(f"device_gate: {msg}", file=sys.stderr)


# --- Parsing esptool v5 output (esptool/__init__.py, cmds.py at v5.4.0) ---


def parse_macs(text):
    """The distinct base MACs in esptool's output ("MAC:" lines; not "BASE MAC:")."""
    macs = set()
    for line in text.splitlines():
        m = re.match(r"^MAC:\s+(\S+)\s*$", line)
        if m:
            macs.add(m.group(1).lower())
    return macs


def parse_field(text, label):
    """The rest of the first line that starts with `label`, stripped, or None."""
    for line in text.splitlines():
        if line.startswith(label):
            return line[len(label):].strip()
    return None


def parse_security(text):
    """("Disabled"/"Enabled"/None, same) for secure boot and flash encryption."""
    secure = None
    encryption = None
    for line in text.splitlines():
        if line in ("Secure Boot: Enabled", "Secure Boot: Disabled"):
            secure = line.split(": ", 1)[1]
        elif line in ("Flash Encryption: Enabled", "Flash Encryption: Disabled"):
            encryption = line.split(": ", 1)[1]
    return secure, encryption


def parse_flash_status(text):
    value = parse_field(text, "Flash memory status:")
    if value is None:
        return None
    try:
        return int(value, 16)
    except ValueError:
        return None


def parse_partition_table(data):
    """Entries of an ESP-IDF partition table, or [] for an erased one.

    Raises ValueError for anything else, so an unreadable table refuses.
    """
    entries = []
    for at in range(0, len(data) - 31, 32):
        entry = data[at:at + 32]
        magic = entry[:2]
        if magic == b"\xff\xff":
            return entries  # end of table (or an erased sector)
        if magic == b"\xeb\xeb":
            continue  # the MD5 entry
        if magic != b"\xaa\x50":
            raise ValueError(f"unknown entry magic {magic.hex()} at 0x{PARTITION_TABLE_OFFSET + at:x}")
        label = entry[12:28].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        entries.append({
            "label": label,
            "type": entry[2],
            "subtype": entry[3],
            "offset": int.from_bytes(entry[4:8], "little"),
            "size": int.from_bytes(entry[8:12], "little"),
        })
    raise ValueError("partition table has no end marker")


def filesystem_partitions(entries):
    return [e for e in entries if e["type"] == 0x01 and e["subtype"] in FILESYSTEM_SUBTYPES]


def load_mac_list(path):
    """MACs from a file, one per line ('#' comments and blank lines allowed)."""
    macs = set()
    try:
        lines = Path(path).read_text(encoding="utf-8").splitlines()
    except OSError as e:
        raise UsageError(f"cannot read {path}: {e}") from e
    for raw in lines:
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        mac = line.lower().replace("-", ":")
        if not MAC_RE.match(mac):
            raise UsageError(f"{path}: not a MAC address: {line!r}")
        macs.add(mac)
    return macs


# --- Talking to the device (read-only) ---


def run_esptool(esptool, port, args):
    cmd = [str(esptool), "--chip", "esp32s3", "--port", port, "--before", "no-reset", "--after", "no-reset", *args]
    try:
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=180, check=False)
    except subprocess.TimeoutExpired as e:
        raise EsptoolError(f"esptool {args[0]} timed out") from e
    except OSError as e:
        raise EsptoolError(f"esptool {args[0]} could not run: {e}") from e
    text = out.stdout + out.stderr
    if out.returncode != 0:
        raise EsptoolError(f"esptool {args[0]} failed (exit {out.returncode}):\n{text.strip()}")
    return text


def read_device(esptool, port, with_table):
    """Facts about the device on `port`, from read-only esptool commands."""
    texts = []
    flash_id = run_esptool(esptool, port, ["flash-id"])
    security = run_esptool(esptool, port, ["get-security-info"])
    status = run_esptool(esptool, port, ["read-flash-status", "--bytes", "2"])
    texts += [flash_id, security, status]
    table = None
    if with_table:
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "partition-table.bin")
            texts.append(run_esptool(esptool, port, [
                "read-flash", f"0x{PARTITION_TABLE_OFFSET:x}", f"0x{PARTITION_TABLE_SIZE:x}", out, "--no-progress"]))
            table = Path(out).read_bytes()
    all_text = "\n".join(texts)
    secure, encryption = parse_security(security)
    manufacturer = parse_field(flash_id, "Manufacturer:")
    status_value = parse_flash_status(status)
    facts = {
        "port": port,
        "chip": parse_field(all_text, "Chip type:"),
        "macs": sorted(parse_macs(all_text)),
        "flash_size": parse_field(flash_id, "Detected flash size:"),
        "flash_manufacturer": manufacturer,
        "flash_device": parse_field(flash_id, "Device:"),
        "secure_boot": secure,
        "flash_encryption": encryption,
        "flash_status": None if status_value is None else f"0x{status_value:04x}",
        "quad_enable": (bool(status_value & QE_BIT) if status_value is not None and manufacturer == GIGADEVICE
                        else None),
    }
    return facts, table


def refusals_for(facts, deny):
    """Why this device must not be written to, as a list of reasons."""
    reasons = []
    chip = facts["chip"] or ""
    if not chip.startswith(EXPECTED_CHIP):
        reasons.append(f"chip is {chip or 'unknown'}, not {EXPECTED_CHIP}")
    if len(facts["macs"]) != 1:
        reasons.append(f"expected exactly one MAC, esptool printed {len(facts['macs'])}")
    elif not MAC_RE.match(facts["macs"][0]):
        reasons.append(f"esptool printed {facts['macs'][0]!r}, not a MAC address in the expected format")
    elif facts["macs"][0] in deny:
        reasons.append("the MAC is on a deny list: this is a device that must not be written to")
    if facts["flash_size"] != EXPECTED_FLASH_SIZE:
        reasons.append(f"flash size is {facts['flash_size'] or 'unknown'}, not {EXPECTED_FLASH_SIZE}")
    if facts["secure_boot"] != "Disabled":
        reasons.append(f"secure boot is {facts['secure_boot'] or 'unknown'}, not Disabled")
    if facts["flash_encryption"] != "Disabled":
        reasons.append(f"flash encryption is {facts['flash_encryption'] or 'unknown'}, not Disabled")
    return reasons


def table_refusals(table, accept_erased=False):
    try:
        entries = parse_partition_table(table)
    except ValueError as e:
        return [], [f"partition table at 0x8000 not recognised ({e})"]
    if not entries and not accept_erased:
        return entries, ["the partition table at 0x8000 is erased: that proves nothing about the rest of the "
                         "flash; pass --accept-erased-table only if this device is known to be blank"]
    found = filesystem_partitions(entries)
    reasons = [
        f"filesystem partition '{e['label']}' ({FILESYSTEM_SUBTYPES[e['subtype']]}) at 0x{e['offset']:x}: "
        "this device has been provisioned; a new Cardputer ADV's factory layout has none"
        for e in found
    ]
    return entries, reasons


# --- Commands ---


def cmd_identify(args, deny):
    out = Path(args.out)
    if out.exists() or out.is_symlink():
        raise UsageError(f"{out} exists; a target record is never replaced (use a new session folder)")
    if not out.parent.is_dir():
        raise UsageError(f"{out.parent} is not a directory")
    facts, table = read_device(args.esptool, args.port, with_table=True)
    reasons = refusals_for(facts, deny)
    entries, more = table_refusals(table, args.accept_erased_table)
    reasons += more
    facts["erased_table_accepted"] = bool(args.accept_erased_table and not entries and not more)
    facts["partitions"] = [
        {"label": e["label"], "type": e["type"], "subtype": e["subtype"], "offset": f"0x{e['offset']:x}",
         "size": f"0x{e['size']:x}"} for e in entries]
    result = {"version": 1, "command": "identify", "ok": not reasons, "refusals": reasons, "device": facts}
    if not reasons:
        result["mac"] = facts["macs"][0]
        fd = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(result, f, indent=2)
            f.write("\n")
    return result


def load_target(path):
    try:
        record = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise UsageError(f"cannot read the target record {path}: {e}") from e
    mac = record.get("mac") if isinstance(record, dict) else None
    if (not isinstance(record, dict) or record.get("version") != 1 or record.get("command") != "identify"
            or record.get("ok") is not True or not isinstance(mac, str) or not MAC_RE.match(mac)):
        raise UsageError(f"{path} is not a target record written by identify")
    return mac


def cmd_check(args, deny):
    target = load_target(args.target)
    facts, _ = read_device(args.esptool, args.port, with_table=False)
    reasons = refusals_for(facts, deny)
    if len(facts["macs"]) == 1 and facts["macs"][0] != target:
        reasons.append("the MAC is not the target's: wrong device or wrong port")
    if target in deny:
        reasons.append("the target record's MAC is on a deny list")
    return {"version": 1, "command": "check", "ok": not reasons, "refusals": reasons, "device": facts}


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Read-only wrong-device gate for Cardputer hardware sessions (docs/hardware-session-1.md).")
    sub = parser.add_subparsers(dest="command", required=True)
    for name, helptext in (("identify", "record the target device (first contact)"),
                           ("check", "confirm the device is the recorded target (before every write)")):
        p = sub.add_parser(name, help=helptext)
        p.add_argument("--port", required=True, help="serial port of the device in download mode")
        p.add_argument("--esptool", default=str(DEFAULT_ESPTOOL),
                       help="esptool executable (default: the pinned PlatformIO package)")
        p.add_argument("--deny-mac-file", action="append", default=[],
                       help="file of MACs that must never be written to, one per line (repeatable)")
        if name == "identify":
            p.add_argument("--out", required=True, help="target record to create (never overwritten)")
            p.add_argument("--accept-erased-table", action="store_true",
                           help="accept an erased partition table (only for a device known to be blank)")
        else:
            p.add_argument("--target", required=True, help="target record written by identify")
    args = parser.parse_args(argv)

    try:
        # An unset shell variable gives --port "". Never let esptool go
        # looking for a device on its own.
        if not args.port or not os.path.exists(args.port):
            raise UsageError(f"port {args.port!r} does not exist: set PORT to the device's /dev/cu.usbmodem... port")
        if not os.access(args.esptool, os.X_OK):
            log(f"esptool not found or not executable: {args.esptool}")
            return 3
        deny = set()
        for path in args.deny_mac_file:
            deny |= load_mac_list(path)
        result = cmd_identify(args, deny) if args.command == "identify" else cmd_check(args, deny)
    except UsageError as e:
        log(str(e))
        return 2
    except EsptoolError as e:
        log(str(e))
        log("is the device in download mode on that port? Nothing was written.")
        return 5
    json.dump(result, sys.stdout, indent=2)
    sys.stdout.write("\n")
    if result["ok"]:
        log(f"{args.command}: OK, target {result['device']['macs'][0]} on {args.port}")
        return 0
    for reason in result["refusals"]:
        log(f"REFUSED: {reason}")
    return 1


if __name__ == "__main__":
    sys.exit(main())

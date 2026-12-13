#!/usr/bin/env python3
"""Wrong-device gate for hardware sessions (docs/hardware-session-1.md).

Talks to the device in ROM download mode on one serial port, with read-only
esptool commands only, and refuses unless it is the intended target:

  identify  First contact, before anything is written. Records the target:
            chip, MAC, flash size and ID, security state, flash status
            register, the partition table. Refuses (and records nothing)
            unless the chip is an ESP32-S3 with exactly one MAC, 8 MB of
            flash, secure boot and flash encryption off, the MAC on no deny
            list, and the partition table at 0x8000 is:
            - well formed by ESP-IDF's rules: entries then an end marker
              within 0xC00 bytes, a matching MD5 entry if there is one and
              nothing after it, offsets aligned (apps to 64 KiB), app sizes
              in 4 KiB, nothing below 0x9000, beyond 8 MB or overlapping;
            - free of filesystem partitions (FAT, SPIFFS, LittleFS). The lab
              device's MeshCore identity lives in one, so this refuses a
              provisioned device taken for the new one;
            - M5Stack's factory layout, exactly (FACTORY_LAYOUT below: the
              Cardputer-Adv UserDemo's nvs, otadata, phy_init, factory, with
              its MD5), in a sector whose every byte is the published one
              (FACTORY_SECTOR_SHA256). Another layout is refused unless the
              owner, having read the printed partitions, passes
              --accept-unexpected-layout; the record then says so. That flag
              never gets past any other refusal.
            An erased table (the whole 4 KiB sector FF) proves nothing about
            the rest of the flash, so it is refused too unless
            --accept-erased-table says the device is known to be blank. A
            sector with no partitions but other bytes (an MD5 entry alone,
            anything after an end marker) is not erased: it is refused.
            What identify can't establish: that a device whose table matches
            is new (any device running the factory demo matches), or that the
            flash beyond the table holds only what the layout says.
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
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def default_esptool():
    """The pinned esptool in the PlatformIO core directory the build uses.

    PLATFORMIO_CORE_DIR, when set, names that directory: the session setup
    exports it, and one core directory may serve several checkouts (firmware
    README), so this checkout may have no .cache of its own. Without it, the
    README's default layout: .cache/platformio in this checkout.
    """
    core = os.environ.get("PLATFORMIO_CORE_DIR")
    base = Path(core) if core else REPO_ROOT / ".cache" / "platformio"
    return base / "packages" / "tool-esptool" / "esptool"


EXPECTED_CHIP = "ESP32-S3"
EXPECTED_FLASH_SIZE = "8MB"
FLASH_BYTES = 8 * 1024 * 1024

# The ESP-IDF partition table format and the rules ESP-IDF itself applies to
# it [V]: v5.5.5 (b774170) and v5.4.2 (f5c3654, the factory demo's IDF),
# components/partition_table/gen_esp32part.py (from_binary, to_binary, verify,
# ALIGNMENT) and components/bootloader_support/src/flash_partitions.c
# (esp_partition_table_verify), include/esp_flash_partitions.h.
PARTITION_TABLE_OFFSET = 0x8000
PARTITION_TABLE_SIZE = 0x1000  # one sector; partitions start after it
PARTITION_TABLE_MAX_LEN = 0xC00  # ESP_PARTITION_TABLE_MAX_LEN: 96 entries incl. MD5 and end
ENTRY_MAGIC = b"\xaa\x50"  # ESP_PARTITION_MAGIC 0x50AA, little-endian
MD5_MAGIC = b"\xeb\xeb"  # ESP_PARTITION_MAGIC_MD5; the digest is at byte 16
END_MARKER = b"\xff" * 32  # gen_esp32part.py's end of table
APP_TYPE = 0x00
DATA_TYPE = 0x01
# Types 0x02/0x03 subtype 0 (primary bootloader, primary partition table) may
# sit below the table (IDF 5.5); nothing else may.
BELOW_TABLE_TYPES = {(0x02, 0x00), (0x03, 0x00)}
APP_ALIGN = 0x10000
SECTOR = 0x1000
# ESP-IDF partition data subtypes that hold a filesystem.
FILESYSTEM_SUBTYPES = {0x81: "fat", 0x82: "spiffs", 0x83: "littlefs"}
# A new Cardputer ADV's layout as M5Stack publishes it: the Cardputer-Adv
# UserDemo's partitions.csv, identical at tags ADV-V0.2 and ADV-V0.3
# (452db44) and on branch CardputerADV at 9d71903, unchanged since f0a0d5b
# (2025-08-29) [V]. The sector at 0x8000 of the published ADV-V0.3 image is
# exactly these entries, the MD5 entry and FF [V, digest in
# test_device_gate.py]. That a unit ships with this layout is [I][HW]: M5Stack
# doesn't say which build a unit leaves the factory with.
# (label, type, subtype, offset, size, flags)
FACTORY_LAYOUT = (
    ("nvs", DATA_TYPE, 0x02, 0x9000, 0x4000, 0),
    ("otadata", DATA_TYPE, 0x00, 0xD000, 0x2000, 0),
    ("phy_init", DATA_TYPE, 0x01, 0xF000, 0x1000, 0),
    ("factory", APP_TYPE, 0x00, 0x10000, 0x400000, 0),
)
# The whole sector at 0x8000 of the published ADV-V0.3 image (FACTORY_LAYOUT,
# its MD5 entry, then FF). The parser never reads the MD5 entry's padding or
# the bytes after the end marker; this digest covers them [V, test_device_gate.py].
FACTORY_SECTOR_SHA256 = "45243667c992f4a759d67ddd21c52b130d7fec406b337d2dba24377a599e7f5f"
# Partition types and subtypes beyond these are not judged one by one. The
# filesystem refusal looks at data subtypes 0x81-0x83 only; custom types and
# subtypes (0x40-0xFE) have no meaning ESP-IDF defines, so nothing here can
# tell what they hold. Any partition beyond the factory four makes the layout
# unexpected, so such a table reaches a record only through the owner's
# --accept-unexpected-layout.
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
    """(entries, md5) of an ESP-IDF partition table: md5 is "valid" or "absent".

    An erased table gives ([], "absent"). Raises ValueError for anything
    gen_esp32part.py or the bootloader would reject, and for an entry after
    the MD5 entry (the checksum wouldn't cover it), so such a table refuses.
    """
    entries = []
    md5_seen = False
    for at in range(0, PARTITION_TABLE_MAX_LEN, 32):
        entry = data[at:at + 32]
        where = PARTITION_TABLE_OFFSET + at
        if entry == END_MARKER:
            return entries, "valid" if md5_seen else "absent"
        if md5_seen:
            raise ValueError(f"an entry at 0x{where:x} comes after the MD5 entry, which doesn't cover it")
        magic = entry[:2]
        if magic == MD5_MAGIC and not entries:
            raise ValueError(f"an MD5 entry with no partition before it at 0x{where:x}")
        if magic == MD5_MAGIC:
            # The digest covers every byte before this entry (both verifiers).
            if entry[16:32] != hashlib.md5(data[:at]).digest():
                raise ValueError(f"the MD5 entry at 0x{where:x} doesn't match the entries before it")
            md5_seen = True
            continue
        if magic != ENTRY_MAGIC or len(entry) != 32:
            raise ValueError(f"unknown entry magic {magic.hex()} at 0x{where:x}")
        label = entry[12:28].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        entries.append({
            "label": label,
            "type": entry[2],
            "subtype": entry[3],
            "offset": int.from_bytes(entry[4:8], "little"),
            "size": int.from_bytes(entry[8:12], "little"),
            "flags": int.from_bytes(entry[28:32], "little"),
        })
    raise ValueError(f"no end marker in the first 0x{PARTITION_TABLE_MAX_LEN:x} bytes")


def structure_refusals(entries):
    """Where a parsed table breaks ESP-IDF's placement rules (gen_esp32part.py verify, the bootloader)."""
    reasons = []
    for e in entries:
        name = f"partition '{e['label']}' at 0x{e['offset']:x}"
        align = APP_ALIGN if e["type"] == APP_TYPE else SECTOR
        if e["offset"] % align:
            reasons.append(f"{name}: offset not aligned to 0x{align:x}")
        if e["type"] == APP_TYPE and e["size"] % SECTOR:
            reasons.append(f"{name}: app size 0x{e['size']:x} is not a multiple of 0x{SECTOR:x}")
        if e["offset"] + e["size"] > FLASH_BYTES:
            reasons.append(f"{name}: ends at 0x{e['offset'] + e['size']:x}, beyond the 8 MB flash")
        if (e["offset"] < PARTITION_TABLE_OFFSET + PARTITION_TABLE_SIZE
                and (e["type"], e["subtype"]) not in BELOW_TABLE_TYPES):
            reasons.append(f"{name}: below 0x{PARTITION_TABLE_OFFSET + PARTITION_TABLE_SIZE:x}, over the bootloader "
                           "or the table")
    last = None
    for e in sorted(entries, key=lambda e: e["offset"]):
        if last is not None and e["offset"] < last["offset"] + last["size"]:
            reasons.append(f"partition '{e['label']}' at 0x{e['offset']:x} overlaps '{last['label']}' "
                           f"(0x{last['offset']:x}-0x{last['offset'] + last['size'] - 1:x})")
        last = e
    return reasons


def describe(t):
    label, ptype, subtype, offset, size, flags = t
    return f"{label} {ptype:#04x}/{subtype:#04x} at 0x{offset:x} size 0x{size:x} flags 0x{flags:x}"


def factory_differences(entries, md5, sector_sha256):
    """How a parsed table differs from FACTORY_LAYOUT and its sector, as readable lines; [] if it is that layout."""
    actual = [(e["label"], e["type"], e["subtype"], e["offset"], e["size"], e["flags"]) for e in entries]
    expected = list(FACTORY_LAYOUT)
    diffs = []
    if actual != expected:
        diffs += [f"missing: {describe(t)}" for t in expected if t not in actual]
        diffs += [f"not in the factory layout: {describe(t)}" for t in actual if t not in expected]
        if not diffs:
            diffs.append("the factory entries, in another order")
    if md5 != "valid":
        diffs.append("no MD5 entry (the factory table has one)")
    if not diffs and sector_sha256 != FACTORY_SECTOR_SHA256:
        diffs.append(f"the factory entries, but other bytes of the sector differ from M5Stack's published factory "
                     f"sector (SHA-256 {sector_sha256[:12]}..., published {FACTORY_SECTOR_SHA256[:12]}...)")
    return diffs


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


def run_esptool(esptool, port, args, timeout=180):
    cmd = [str(esptool), "--chip", "esp32s3", "--port", port, "--before", "no-reset", "--after", "no-reset", *args]
    try:
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, check=False)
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


def table_facts(table, accept_erased=False, accept_unexpected=False):
    """(facts, refusals) for the partition table sector read at identify.

    --accept-unexpected-layout only waives the factory-layout match; every
    other refusal here (malformed, filesystem partition, erased) stands.
    """
    facts = {
        "partition_table_sha256": hashlib.sha256(table).hexdigest(),
        "partition_table_md5": None,
        "layout": None,
        "layout_differences": [],
        "erased_table_accepted": False,
        "unexpected_layout_accepted": False,
        "partitions": [],
    }
    if len(table) != PARTITION_TABLE_SIZE:
        return facts, [f"partition table at 0x8000 not recognised (read {len(table)} bytes, not 0x1000)"]
    try:
        entries, md5 = parse_partition_table(table)
    except ValueError as e:
        return facts, [f"partition table at 0x8000 not recognised ({e})"]
    facts["partition_table_md5"] = md5
    facts["partitions"] = [
        {"label": e["label"], "type": e["type"], "subtype": e["subtype"], "offset": f"0x{e['offset']:x}",
         "size": f"0x{e['size']:x}", "flags": f"0x{e['flags']:x}"} for e in entries]
    if not entries and table != b"\xff" * PARTITION_TABLE_SIZE:
        return facts, ["partition table at 0x8000 not recognised (no partitions, but the sector isn't erased)"]
    if not entries:
        facts["layout"] = "erased"
        if not accept_erased:
            return facts, ["the partition table at 0x8000 is erased: that proves nothing about the rest of the "
                           "flash; pass --accept-erased-table only if this device is known to be blank"]
        facts["erased_table_accepted"] = True
        return facts, []
    reasons = structure_refusals(entries)
    reasons += [
        f"filesystem partition '{e['label']}' ({FILESYSTEM_SUBTYPES[e['subtype']]}) at 0x{e['offset']:x}: "
        "this device has been provisioned; a new Cardputer ADV's factory layout has none"
        for e in filesystem_partitions(entries)
    ]
    diffs = factory_differences(entries, md5, facts["partition_table_sha256"])
    facts["layout"] = "unexpected" if diffs else "factory"
    facts["layout_differences"] = diffs
    if diffs and accept_unexpected:
        facts["unexpected_layout_accepted"] = True
    elif diffs:
        reasons.append("the partition table is not the known factory layout (M5Stack's Cardputer-Adv UserDemo: "
                       "nvs, otadata, phy_init, factory): " + "; ".join(diffs) + ". Only if the device is new and the "
                       "printed partitions look legitimate may the owner pass --accept-unexpected-layout")
    return facts, reasons


# --- Commands ---


def cmd_identify(args, deny):
    out = Path(args.out)
    if out.exists() or out.is_symlink():
        raise UsageError(f"{out} exists; a target record is never replaced (use a new session folder)")
    if not out.parent.is_dir():
        raise UsageError(f"{out.parent} is not a directory")
    facts, table = read_device(args.esptool, args.port, with_table=True)
    reasons = refusals_for(facts, deny)
    more_facts, more = table_facts(table, args.accept_erased_table, args.accept_unexpected_layout)
    facts.update(more_facts)
    reasons += more
    result = {"version": 1, "command": "identify", "ok": not reasons, "refusals": reasons, "device": facts}
    if not reasons:
        result["mac"] = facts["macs"][0]
        try:
            fd = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        except FileExistsError as e:
            raise UsageError(f"{out} appeared while the device was read; a target record is never replaced") from e
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(result, f, indent=2)
            f.write("\n")
    return result


def target_mac(record, path):
    """The MAC of a parsed target record written by identify; UsageError if it is not one."""
    mac = record.get("mac") if isinstance(record, dict) else None
    if (not isinstance(record, dict) or record.get("version") != 1 or record.get("command") != "identify"
            or record.get("ok") is not True or not isinstance(mac, str) or not MAC_RE.match(mac)):
        raise UsageError(f"{path} is not a target record written by identify")
    return mac


def load_target(path):
    try:
        record = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise UsageError(f"cannot read the target record {path}: {e}") from e
    return target_mac(record, path)


def check_target(esptool, port, target, deny):
    """The device facts on `port`, and why it is not the target with MAC `target` ([] if it is)."""
    facts, _ = read_device(esptool, port, with_table=False)
    reasons = refusals_for(facts, deny)
    if len(facts["macs"]) == 1 and facts["macs"][0] != target:
        reasons.append("the MAC is not the target's: wrong device or wrong port")
    if target in deny:
        reasons.append("the target record's MAC is on a deny list")
    return facts, reasons


def cmd_check(args, deny):
    target = load_target(args.target)
    facts, reasons = check_target(args.esptool, args.port, target, deny)
    return {"version": 1, "command": "check", "ok": not reasons, "refusals": reasons, "device": facts}


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Read-only wrong-device gate for Cardputer hardware sessions (docs/hardware-session-1.md).")
    sub = parser.add_subparsers(dest="command", required=True)
    for name, helptext in (("identify", "record the target device (first contact)"),
                           ("check", "confirm the device is the recorded target (before every write)")):
        p = sub.add_parser(name, help=helptext)
        p.add_argument("--port", required=True, help="serial port of the device in download mode")
        p.add_argument("--esptool", default=str(default_esptool()),
                       help="esptool executable (default: the pinned package in $PLATFORMIO_CORE_DIR, "
                            "else in this checkout's .cache/platformio)")
        p.add_argument("--deny-mac-file", action="append", default=[],
                       help="file of MACs that must never be written to, one per line (repeatable)")
        if name == "identify":
            p.add_argument("--out", required=True, help="target record to create (never overwritten)")
            p.add_argument("--accept-erased-table", action="store_true",
                           help="accept an erased partition table (only for a device known to be blank)")
            p.add_argument("--accept-unexpected-layout", action="store_true",
                           help="the owner accepts a well-formed table that isn't the factory layout, after reading "
                                "it; recorded in the target record. Never waives any other refusal")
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
        if result["device"].get("unexpected_layout_accepted"):
            log("unexpected layout accepted by the owner (recorded): " + "; ".join(result["device"]["layout_differences"]))
        return 0
    for reason in result["refusals"]:
        log(f"REFUSED: {reason}")
    return 1


if __name__ == "__main__":
    sys.exit(main())

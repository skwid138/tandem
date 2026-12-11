#!/usr/bin/env python3
"""Tests for device_gate.py, against a fake esptool (no device, no serial port).

The fake prints what esptool v5.4.0 prints for these commands (esptool/__init__.py
banner and read_mac, cmds.py print_flash_id, get_security_info and
read_flash_status) and logs every invocation, so the tests also check that the
gate only ever reads and never resets a running device.

Run: python3 -I firmware/cardputer/scripts/test_device_gate.py
"""

import hashlib
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
GATE = HERE / "device_gate.py"
sys.path.insert(0, str(HERE))
import device_gate  # noqa: E402

TARGET_MAC = "aa:bb:cc:00:11:22"
LAB_MAC = "aa:bb:cc:99:88:77"

FAKE_ESPTOOL = r'''
import json, os, shutil, sys
args = sys.argv[1:]
with open(os.environ["FAKE_LOG"], "a") as f:
    f.write(json.dumps(args) + "\n")
if args == ["version"]:
    print("esptool v5.4.0\n5.4.0"); sys.exit(0)
sub = next(a for a in args if not a.startswith("-") and a not in (
    "esp32s3", os.environ["FAKE_PORT"], "no-reset"))
if os.environ.get("FAKE_FAIL_ON") == sub:
    print("A fatal error occurred: Failed to connect to ESP32-S3: No serial data received.", file=sys.stderr)
    sys.exit(2)
mac = os.environ.get("FAKE_MAC", "")
if sub == "flash-id" and os.environ.get("FAKE_MAC_FLASH_ID"):
    mac = os.environ["FAKE_MAC_FLASH_ID"]
print(f"Connected to ESP32-S3 on {os.environ['FAKE_PORT']}:")
print(f"{'Chip type:':<20}{os.environ.get('FAKE_CHIP', 'ESP32-S3 (QFN56) (revision v0.2)')}")
print(f"{'Features:':<20}Wi-Fi, BT 5 (LE), Dual Core + LP Core, 240MHz, Embedded Flash 8MB (GD)")
print(f"{'Crystal frequency:':<20}40MHz")
print(f"{'USB mode:':<20}USB-Serial/JTAG")
if mac:
    print(f"{'MAC:':<20}{mac}")
print()
print("Stub flasher is already running. No upload is necessary.")
if sub == "flash-id":
    print("Flash Memory Information:")
    print("=========================")
    print(f"Manufacturer: {os.environ.get('FAKE_MANUFACTURER', 'c8')}")
    print("Device: 4017")
    print(f"Detected flash size: {os.environ.get('FAKE_FLASH_SIZE', '8MB')}")
elif sub == "get-security-info":
    print("Security Information:")
    print("=====================")
    print("Flags: 0x00000000 (0b0)")
    if os.environ.get("FAKE_SECURE") != "missing":
        print(f"Secure Boot: {os.environ.get('FAKE_SECURE', 'Disabled')}")
    if os.environ.get("FAKE_ENCRYPTION") != "missing":
        print(f"Flash Encryption: {os.environ.get('FAKE_ENCRYPTION', 'Disabled')}")
    print("SPI Boot Crypt Count (SPI_BOOT_CRYPT_CNT): 0x0")
elif sub == "read-flash-status":
    print(f"Flash memory status: {os.environ.get('FAKE_STATUS', '0x0200')}")
elif sub == "read-flash":
    out = args[args.index("read-flash") + 3]
    shutil.copyfile(os.environ["FAKE_TABLE"], out)
    print("Read 4096 bytes from 0x00008000 in 0.1 seconds (327.7 kbit/s) to 'partition-table.bin'.")
else:
    print(f"fake esptool: unexpected command {sub}", file=sys.stderr); sys.exit(9)
'''

READ_ONLY = {"flash-id", "get-security-info", "read-flash-status", "read-flash"}


def entry(label, ptype, subtype, offset, size):
    name = label.encode().ljust(16, b"\x00")
    return (b"\xaa\x50" + bytes([ptype, subtype]) + offset.to_bytes(4, "little") + size.to_bytes(4, "little")
            + name + b"\x00" * 4)


def table(*entries):
    body = b"".join(entries)
    md5 = b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(body).digest()
    return (body + md5).ljust(4096, b"\xff")


# The M5Stack UserDemo ADV-V0.3 layout (cardputer-lab firmware catalog).
FACTORY = table(entry("nvs", 1, 0x02, 0x9000, 0x4000), entry("otadata", 1, 0x00, 0xD000, 0x2000),
                entry("phy_init", 1, 0x01, 0xF000, 0x1000), entry("factory", 0, 0x00, 0x10000, 0x400000))
# A Launcher layout with MeshCore's identity partition (cardputer-lab docs).
LAB = table(entry("nvs", 1, 0x02, 0x9000, 0x5000), entry("otadata", 1, 0x00, 0xE000, 0x2000),
            entry("app0", 0, 0x20, 0x10000, 0x160000), entry("meshco", 0, 0x10, 0x170000, 0x170000),
            entry("mcdata", 1, 0x82, 0x2E0000, 0x70000))
# Arduino's default_8MB.csv, which the game's merged image installs.
GAME = table(entry("nvs", 1, 0x02, 0x9000, 0x5000), entry("otadata", 1, 0x00, 0xE000, 0x2000),
             entry("app0", 0, 0x10, 0x10000, 0x330000), entry("app1", 0, 0x11, 0x340000, 0x330000),
             entry("spiffs", 1, 0x82, 0x670000, 0x180000), entry("coredump", 1, 0x03, 0x7F0000, 0x10000))
ERASED = b"\xff" * 4096


class GateTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.esptool = self.dir / "esptool"
        self.esptool.write_text(f"#!{sys.executable} -I\n{FAKE_ESPTOOL}")
        self.esptool.chmod(self.esptool.stat().st_mode | stat.S_IXUSR)
        self.log = self.dir / "esptool-calls.jsonl"
        self.port = str(self.dir / "cu.usbmodem-test")  # stands in for the device node
        Path(self.port).write_text("")
        self.env = dict(os.environ, FAKE_LOG=str(self.log), FAKE_PORT=self.port, FAKE_MAC=TARGET_MAC)
        self.use_table(FACTORY)
        self.deny = self.dir / "lab-mac.txt"
        self.deny.write_text(LAB_MAC + "\n")

    def tearDown(self):
        self.tmp.cleanup()

    def use_table(self, data):
        path = self.dir / "table.bin"
        path.write_bytes(data)
        self.env["FAKE_TABLE"] = str(path)

    def gate(self, *args, port=None):
        port = self.port if port is None else port
        proc = subprocess.run([sys.executable, "-I", str(GATE), *args, "--port", port, "--esptool", str(self.esptool)],
                              capture_output=True, text=True, env=self.env)
        result = json.loads(proc.stdout) if proc.stdout.strip() else None
        return proc.returncode, result, proc.stderr

    def identify(self, out=None, deny=True, extra=()):
        out = out or self.dir / "target.json"
        extra = (["--deny-mac-file", str(self.deny)] if deny else []) + list(extra)
        return self.gate("identify", "--out", str(out), *extra)

    def calls(self):
        if not self.log.exists():
            return []
        return [json.loads(line) for line in self.log.read_text().splitlines()]

    def assert_read_only_calls(self):
        for call in self.calls():
            self.assertEqual(call[:8], ["--chip", "esp32s3", "--port", self.port, "--before", "no-reset", "--after",
                                        "no-reset"], call)
            self.assertIn(call[8], READ_ONLY, call)


class IdentifyTest(GateTest):
    def test_new_device_is_recorded(self):
        code, result, _ = self.identify()
        self.assertEqual(code, 0)
        self.assertEqual(result["version"], 1)
        self.assertTrue(result["ok"])
        self.assertEqual(result["mac"], TARGET_MAC)
        record = self.dir / "target.json"
        self.assertEqual(json.loads(record.read_text())["mac"], TARGET_MAC)
        self.assertEqual(stat.S_IMODE(record.stat().st_mode), 0o600)
        self.assertEqual(result["device"]["flash_status"], "0x0200")
        self.assertIs(result["device"]["quad_enable"], True)
        self.assertEqual([p["label"] for p in result["device"]["partitions"]],
                         ["nvs", "otadata", "phy_init", "factory"])
        self.assertFalse(result["device"]["erased_table_accepted"])
        self.assert_read_only_calls()
        self.assertEqual({c[8] for c in self.calls()}, READ_ONLY)

    def test_erased_partition_table_is_refused_without_the_flag(self):
        # Review 3, E11: an erased table proves nothing about what else the
        # flash holds; a new ADV ships with the factory demo's table.
        self.use_table(ERASED)
        code, result, _ = self.identify()
        self.assert_refused(code, result, "erased")

    def test_erased_partition_table_is_accepted_with_the_flag(self):
        self.use_table(ERASED)
        code, result, _ = self.identify(extra=["--accept-erased-table"])
        self.assertEqual(code, 0)
        self.assertEqual(result["device"]["partitions"], [])
        self.assertTrue(result["device"]["erased_table_accepted"])

    def test_the_flag_changes_nothing_for_a_real_table(self):
        self.use_table(LAB)
        code, result, _ = self.identify(extra=["--accept-erased-table"])
        self.assert_refused(code, result, "filesystem partition 'mcdata'")

    def test_quad_enable_clear_is_recorded_not_refused(self):
        self.env["FAKE_STATUS"] = "0x0000"
        code, result, _ = self.identify()
        self.assertEqual(code, 0)
        self.assertIs(result["device"]["quad_enable"], False)

    def test_quad_enable_unknown_for_other_flash_makers(self):
        self.env["FAKE_MANUFACTURER"] = "20"
        code, result, _ = self.identify()
        self.assertEqual(code, 0)
        self.assertIsNone(result["device"]["quad_enable"])

    def assert_refused(self, code, result, text):
        self.assertEqual(code, 1)
        self.assertFalse(result["ok"])
        self.assertTrue(any(text in r for r in result["refusals"]), result["refusals"])
        self.assertFalse((self.dir / "target.json").exists())
        self.assert_read_only_calls()

    def test_lab_layout_is_refused(self):
        self.use_table(LAB)
        code, result, _ = self.identify()
        self.assert_refused(code, result, "filesystem partition 'mcdata'")

    def test_game_layout_is_refused(self):
        self.use_table(GAME)
        code, result, _ = self.identify()
        self.assert_refused(code, result, "filesystem partition 'spiffs'")

    def test_unrecognised_table_is_refused(self):
        self.use_table(b"\x12\x34" + b"\x00" * 4094)
        code, result, _ = self.identify()
        self.assert_refused(code, result, "not recognised")

    def test_unknown_entry_before_the_end_is_refused(self):
        self.use_table((b"\x12\x34" + b"\x00" * 30).ljust(4096, b"\xff"))
        code, result, _ = self.identify()
        self.assert_refused(code, result, "unknown entry magic 1234")

    def test_table_without_end_is_refused(self):
        self.use_table(entry("nvs", 1, 0x02, 0x9000, 0x4000) * 128)
        code, result, _ = self.identify()
        self.assert_refused(code, result, "no end marker")

    def test_deny_listed_mac_is_refused(self):
        self.env["FAKE_MAC"] = LAB_MAC
        code, result, _ = self.identify()
        self.assert_refused(code, result, "deny list")

    def test_deny_list_ignores_case_dashes_and_comments(self):
        self.deny.write_text("# the lab device\n\n" + LAB_MAC.upper().replace(":", "-") + "\n")
        self.env["FAKE_MAC"] = LAB_MAC
        code, result, _ = self.identify()
        self.assert_refused(code, result, "deny list")

    def test_two_macs_are_refused(self):
        self.env["FAKE_MAC_FLASH_ID"] = LAB_MAC
        code, result, _ = self.identify()
        self.assert_refused(code, result, "exactly one MAC")

    def test_mac_in_another_format_is_refused(self):
        # A later esptool printing the MAC differently must refuse, not record it.
        self.env["FAKE_MAC"] = "aa-bb-cc-00-11-22"
        code, result, _ = self.identify()
        self.assert_refused(code, result, "not a MAC address")

    def test_no_mac_is_refused(self):
        self.env["FAKE_MAC"] = ""
        code, result, _ = self.identify()
        self.assert_refused(code, result, "exactly one MAC")

    def test_other_chip_is_refused(self):
        self.env["FAKE_CHIP"] = "ESP32-S2 (revision v0.0)"
        code, result, _ = self.identify()
        self.assert_refused(code, result, "not ESP32-S3")

    def test_other_flash_size_is_refused(self):
        self.env["FAKE_FLASH_SIZE"] = "4MB"
        code, result, _ = self.identify()
        self.assert_refused(code, result, "flash size is 4MB")

    def test_secure_boot_is_refused(self):
        self.env["FAKE_SECURE"] = "Enabled"
        code, result, _ = self.identify()
        self.assert_refused(code, result, "secure boot")

    def test_flash_encryption_is_refused(self):
        self.env["FAKE_ENCRYPTION"] = "Enabled"
        code, result, _ = self.identify()
        self.assert_refused(code, result, "flash encryption")

    def test_unreported_security_state_is_refused(self):
        for var, text in (("FAKE_SECURE", "secure boot is unknown"), ("FAKE_ENCRYPTION", "flash encryption is unknown")):
            with self.subTest(var=var):
                env = dict(self.env)
                self.env[var] = "missing"
                code, result, _ = self.identify()
                self.assert_refused(code, result, text)
                self.env = env

    def test_esptool_failure_stops_without_a_record(self):
        for command in sorted(READ_ONLY):
            with self.subTest(command=command):
                self.env["FAKE_FAIL_ON"] = command
                code, result, err = self.identify()
                self.assertEqual(code, 5)
                self.assertIsNone(result)
                self.assertIn("Nothing was written", err)
                self.assertFalse((self.dir / "target.json").exists())

    def test_missing_esptool(self):
        self.esptool.unlink()
        code, result, _ = self.identify()
        self.assertEqual(code, 3)
        self.assertEqual(self.calls(), [])

    def test_existing_record_is_never_replaced(self):
        out = self.dir / "target.json"
        out.write_text("{}")
        code, _, err = self.identify(out)
        self.assertEqual(code, 2)
        self.assertIn("never replaced", err)
        self.assertEqual(out.read_text(), "{}")
        self.assertEqual(self.calls(), [])

    def test_missing_or_empty_port_is_a_usage_error(self):
        # An unset shell variable gives --port "": never let esptool look for a device itself.
        for port in ("", str(self.dir / "no-such-port")):
            with self.subTest(port=port):
                code, _, err = self.gate("identify", "--out", str(self.dir / "target.json"), port=port)
                self.assertEqual(code, 2)
                self.assertIn("port", err)
        self.assertEqual(self.calls(), [])
        self.assertFalse((self.dir / "target.json").exists())

    def test_malformed_deny_file_is_a_usage_error(self):
        self.deny.write_text("not-a-mac\n")
        code, _, _ = self.identify()
        self.assertEqual(code, 2)
        self.assertEqual(self.calls(), [])


class CheckTest(GateTest):
    def setUp(self):
        super().setUp()
        code, _, _ = self.identify()
        self.assertEqual(code, 0)
        self.log.unlink()
        self.use_table(GAME)  # after the game was written; check ignores the table

    def check(self, target=None):
        return self.gate("check", "--target", str(target or self.dir / "target.json"),
                         "--deny-mac-file", str(self.deny))

    def test_target_passes(self):
        code, result, _ = self.check()
        self.assertEqual(code, 0)
        self.assertTrue(result["ok"])
        self.assert_read_only_calls()
        self.assertNotIn("read-flash", {c[8] for c in self.calls()})

    def test_another_device_is_refused(self):
        self.env["FAKE_MAC"] = "aa:bb:cc:00:11:23"
        code, result, _ = self.check()
        self.assertEqual(code, 1)
        self.assertTrue(any("not the target's" in r for r in result["refusals"]))

    def test_lab_device_is_refused(self):
        self.env["FAKE_MAC"] = LAB_MAC
        code, result, _ = self.check()
        self.assertEqual(code, 1)
        self.assertTrue(any("deny list" in r for r in result["refusals"]))

    def test_target_on_deny_list_is_refused(self):
        self.deny.write_text(TARGET_MAC + "\n")
        code, result, _ = self.check()
        self.assertEqual(code, 1)
        self.assertTrue(any("target record's MAC is on a deny list" in r for r in result["refusals"]))

    def test_security_still_checked(self):
        self.env["FAKE_ENCRYPTION"] = "Enabled"
        code, _, _ = self.check()
        self.assertEqual(code, 1)

    def test_device_not_in_download_mode(self):
        self.env["FAKE_FAIL_ON"] = "flash-id"
        code, result, _ = self.check()
        self.assertEqual(code, 5)
        self.assertIsNone(result)

    def test_bad_target_records(self):
        bad = self.dir / "bad.json"
        for content in ("", "[]", '{"version": 1, "mac": "aa:bb:cc:00:11:22"}',
                        '{"version": 1, "command": "identify", "ok": false, "mac": "aa:bb:cc:00:11:22"}',
                        '{"version": 1, "command": "identify", "ok": true, "mac": "AABBCC001122"}'):
            with self.subTest(content=content):
                bad.write_text(content)
                code, _, _ = self.check(bad)
                self.assertEqual(code, 2)
        self.assertEqual(self.calls(), [])


class ParseTest(unittest.TestCase):
    def test_base_mac_lines_are_not_the_mac(self):
        text = "MAC:                aa:bb:cc:00:11:22\nBASE MAC:           aa:bb:cc:00:11:20\n"
        self.assertEqual(device_gate.parse_macs(text), {TARGET_MAC})

    def test_mac_case_is_normalised(self):
        self.assertEqual(device_gate.parse_macs("MAC: AA:BB:CC:00:11:22\n"), {TARGET_MAC})

    def test_flash_status(self):
        self.assertEqual(device_gate.parse_flash_status("Flash memory status: 0x0200\n"), 0x200)
        self.assertIsNone(device_gate.parse_flash_status("nothing\n"))

    def test_partition_table_entries(self):
        entries = device_gate.parse_partition_table(FACTORY)
        self.assertEqual(entries[3], {"label": "factory", "type": 0, "subtype": 0, "offset": 0x10000,
                                      "size": 0x400000})
        self.assertEqual(device_gate.filesystem_partitions(entries), [])

    def test_every_filesystem_subtype_counts(self):
        for subtype in (0x81, 0x82, 0x83):
            data = table(entry("data", 1, subtype, 0x400000, 0x10000))
            self.assertEqual(len(device_gate.filesystem_partitions(device_gate.parse_partition_table(data))), 1)
        # An app partition with a filesystem-like subtype number is not one.
        data = table(entry("app", 0, 0x82, 0x10000, 0x10000))
        self.assertEqual(device_gate.filesystem_partitions(device_gate.parse_partition_table(data)), [])


if __name__ == "__main__":
    unittest.main(verbosity=1)

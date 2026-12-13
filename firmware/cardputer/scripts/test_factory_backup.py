#!/usr/bin/env python3
"""Tests for factory_backup.py, against a fake esptool and a synthetic 8 MiB flash.

No device, no serial port, nothing written outside a temporary folder. The fake
prints what esptool v5.4.0 prints for these commands (esptool/__init__.py
banner, cmds.py print_flash_id, get_security_info, read_flash_status,
read_flash and verify_flash) and logs every invocation, so the tests also check
that only read-only commands ever reach the device.

The target record is made by the real device_gate.py identify against the same
synthetic flash, so the two scripts are tested together.

Run: python3 -I firmware/cardputer/scripts/test_factory_backup.py
"""

import hashlib
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
BACKUP = HERE / "factory_backup.py"
GATE = HERE / "device_gate.py"
sys.path.insert(0, str(HERE))
import device_gate  # noqa: E402
import factory_backup  # noqa: E402  (its constants are the contract checked here)

TARGET_MAC = "aa:bb:cc:00:11:22"
OTHER_MAC = "aa:bb:cc:44:55:66"
LAB_MAC = "aa:bb:cc:99:88:77"
FLASH_BYTES = 8 * 1024 * 1024

FAKE_ESPTOOL = r'''
import hashlib, json, os, shutil, sys
args = sys.argv[1:]
with open(os.environ["FAKE_LOG"], "a") as f:
    f.write(json.dumps(args) + "\n")
if args == ["version"]:
    v = os.environ.get("FAKE_VERSION", "5.4.0")
    print(f"esptool v{v}\n{v}"); sys.exit(0)
sub = next(a for a in args if not a.startswith("-") and a not in (
    "esp32s3", os.environ["FAKE_PORT"], "no-reset", "keep"))
if os.environ.get("FAKE_FAIL_ON") == sub:
    print("A fatal error occurred: Failed to connect to ESP32-S3: No serial data received.", file=sys.stderr)
    sys.exit(2)
print(f"Connected to ESP32-S3 on {os.environ['FAKE_PORT']}:")
print(f"{'Chip type:':<20}ESP32-S3 (QFN56) (revision v0.2)")
print(f"{'Features:':<20}Wi-Fi, BT 5 (LE), Dual Core + LP Core, 240MHz, Embedded Flash 8MB (GD)")
print(f"{'MAC:':<20}{os.environ['FAKE_MAC']}")
print()
print("Stub flasher is already running. No upload is necessary.")
flash = os.environ["FAKE_FLASH"]
if sub == "flash-id":
    print("Flash Memory Information:")
    print("Manufacturer: c8")
    print("Device: 4017")
    print("Detected flash size: 8MB")
elif sub == "get-security-info":
    print("Security Information:")
    print("Flags: 0x00000000 (0b0)")
    print("Secure Boot: Disabled")
    print("Flash Encryption: Disabled")
elif sub == "read-flash-status":
    print("Flash memory status: 0x0000")
elif sub == "read-flash":
    i = args.index("read-flash")
    address, size, out = int(args[i + 1], 0), int(args[i + 2], 0), args[i + 3]
    with open(flash, "rb") as f:
        f.seek(address)
        data = f.read(size)
    with open(out, "wb") as f:
        f.write(data)
    print(f"Read {len(data)} bytes from {address:#010x} in 0.1 seconds (327.7 kbit/s) to '{out}'.")
elif sub == "verify-flash":
    image_path = args[-1]
    with open(image_path, "rb") as f:
        image = f.read()
    if os.environ.get("FAKE_CREATE"):
        with open(os.environ["FAKE_CREATE"], "w") as f:
            f.write('{"planted": true}')
    if os.environ.get("FAKE_TOUCH_IMAGE"):
        with open(image_path, "r+b") as f:
            f.seek(0x100000)
            f.write(b"\x00")
    print(f"Verifying {len(image):#x} ({len(image)}) bytes at 0x00000000 in flash against '{image_path}'...")
    if os.environ.get("FAKE_VERIFY_SILENT"):
        sys.exit(0)
    with open(flash, "rb") as f:
        device = f.read(len(image))
    if hashlib.md5(device).digest() == hashlib.md5(image).digest():
        print("Verification successful (digest matched).")
    else:
        print("Verification failed (digest mismatch).")
        print("A fatal error occurred: Verification failed.", file=sys.stderr)
        sys.exit(2)
else:
    print(f"fake esptool: unexpected command {sub}", file=sys.stderr); sys.exit(9)
'''

READ_ONLY = {"flash-id", "get-security-info", "read-flash-status", "read-flash", "verify-flash"}


def factory_table():
    """M5Stack's factory layout sector, as device_gate.py expects it (FACTORY_LAYOUT, its MD5 entry, FF)."""
    body = b""
    for label, ptype, subtype, offset, size, flags in device_gate.FACTORY_LAYOUT:
        body += (b"\xaa\x50" + bytes([ptype, subtype]) + offset.to_bytes(4, "little") + size.to_bytes(4, "little")
                 + label.encode().ljust(16, b"\x00") + flags.to_bytes(4, "little"))
    body += b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(body).digest()
    return body.ljust(0x1000, b"\xff")


def synthetic_flash(seed=b"factory"):
    """8 MiB that stand in for a new device's flash: varied bytes, the factory table at 0x8000."""
    block = hashlib.sha256(seed).digest() * 2048  # 64 KiB
    data = bytearray(block * (FLASH_BYTES // len(block)))
    data[0x8000:0x9000] = factory_table()
    return bytes(data)


class BackupTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.esptool = self.dir / "esptool"
        self.esptool.write_text(f"#!{sys.executable} -I\n{FAKE_ESPTOOL}")
        self.esptool.chmod(self.esptool.stat().st_mode | stat.S_IXUSR)
        self.log = self.dir / "esptool-calls.jsonl"
        self.port = str(self.dir / "cu.usbmodem-test")  # stands in for the device node
        Path(self.port).write_text("")
        self.flash = self.dir / "device-flash.bin"  # what the fake device holds
        self.flash.write_bytes(synthetic_flash())
        self.env = dict(os.environ, FAKE_LOG=str(self.log), FAKE_PORT=self.port, FAKE_MAC=TARGET_MAC,
                        FAKE_FLASH=str(self.flash))
        self.env.pop("PLATFORMIO_CORE_DIR", None)
        self.deny = self.dir / "deny-macs.txt"
        self.deny.write_text(LAB_MAC + "\n")
        self.ev = self.dir / "ev"  # stands in for a session's evidence folder
        self.ev.mkdir()
        self.target = self.ev / "target.json"
        self.image = self.ev / "factory-flash.bin"
        self.record = self.ev / "factory-backup.json"
        code = self.gate("identify", "--out", str(self.target), "--deny-mac-file", str(self.deny))
        self.assertEqual(code, 0, "identify must accept the synthetic factory device")

    def tearDown(self):
        for path in self.ev.iterdir():
            path.chmod(0o600)
        self.tmp.cleanup()

    def gate(self, *args):
        proc = subprocess.run([sys.executable, "-I", str(GATE), *args, "--port", self.port,
                               "--esptool", str(self.esptool)], capture_output=True, text=True, env=self.env)
        return proc.returncode

    def read_flash(self):
        """What stage 1's read-flash leaves: the device's 8 MiB in the image file."""
        shutil.copyfile(self.flash, self.image)

    def run_backup(self, *args, port=None, cwd=None):
        proc = subprocess.run([sys.executable, "-I", str(BACKUP), *args], capture_output=True, text=True, env=self.env,
                              cwd=cwd)
        result = json.loads(proc.stdout) if proc.stdout.strip() else None
        return proc.returncode, result, proc.stderr

    def verify(self, port=None, extra=(), target=None, image=None, out=None):
        return self.run_backup("verify", "--port", self.port if port is None else port, "--esptool",
                               str(self.esptool), "--deny-mac-file", str(self.deny), "--target",
                               str(target or self.target), "--image", str(image or self.image), "--out",
                               str(out or self.record), *extra)

    def checkout(self, name="checkout"):
        """A folder git treats as a work tree: a worktree's `.git` file is enough for the check."""
        tree = self.dir / name
        tree.mkdir()
        (tree / ".git").write_text("gitdir: /elsewhere\n")
        return tree

    def evidence_folder_through_a_symlink_into(self, tree):
        """An evidence root that looks external, `<tmp>/Backups/Tandem/session`, whose `Tandem` is a
        symbolic link to the checkout's ignored `private/`: the files physically live in the checkout."""
        private = tree / "private"
        private.mkdir()
        (self.dir / "Backups").mkdir()
        (self.dir / "Backups" / "Tandem").symlink_to(private, target_is_directory=True)
        ev = self.dir / "Backups" / "Tandem" / "session"
        ev.mkdir()
        return ev

    def require(self, image=None, record=None, target=None):
        return self.run_backup("require", "--target", str(target or self.target), "--image", str(image or self.image),
                               "--record", str(record or self.record))

    def calls(self):
        return [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []

    def assert_read_only_calls(self):
        for call in self.calls():
            if call == ["version"]:  # opens no port
                continue
            self.assertEqual(call[:8], ["--chip", "esp32s3", "--port", self.port, "--before", "no-reset", "--after",
                                        "no-reset"], call)
            self.assertIn(call[8], READ_ONLY, call)

    def assert_refused(self, code, result, text, record_must_not_exist=True):
        self.assertEqual(code, 1, result)
        self.assertFalse(result["ok"])
        self.assertTrue(any(text in r for r in result["refusals"]), result["refusals"])
        if record_must_not_exist:
            self.assertFalse(self.record.exists())
        self.assertEqual([p.name for p in self.ev.iterdir() if p.name.endswith(".tmp")], [])
        self.assert_read_only_calls()

    def verified(self):
        self.read_flash()
        code, result, err = self.verify()
        self.assertEqual(code, 0, err)
        return result


class VerifyTest(BackupTest):
    def test_valid_evidence_is_recorded_and_bound_to_the_target(self):
        result = self.verified()
        record = json.loads(self.record.read_text())
        self.assertEqual(record, result)
        self.assertEqual(record["command"], "factory-backup")
        self.assertIs(record["ok"], True)
        self.assertEqual(record["mac"], TARGET_MAC)
        self.assertEqual(record["target_record_sha256"], hashlib.sha256(self.target.read_bytes()).hexdigest())
        self.assertEqual(record["image"]["bytes"], FLASH_BYTES)
        self.assertEqual(record["image"]["sha256"], hashlib.sha256(self.flash.read_bytes()).hexdigest())
        self.assertEqual(record["image"]["partition_table_sha256"], hashlib.sha256(factory_table()).hexdigest())
        self.assertEqual(record["verification"]["result"], "Verification successful (digest matched).")
        self.assertEqual(record["verification"]["esptool"],
                         {"path": os.path.realpath(self.esptool), "version": "5.4.0"})
        self.assertEqual(record["verification"]["device_at_verification"]["macs"], [TARGET_MAC])
        self.assertIn("not the eFuses, not the flash status register", record["image_holds"])
        self.assertEqual(factory_backup.VERIFY_OK, "Verification successful (digest matched).")  # esptool v5.4.0
        self.assertEqual(stat.S_IMODE(self.record.stat().st_mode), 0o400)
        self.assertEqual(stat.S_IMODE(self.image.stat().st_mode), 0o400)
        self.assert_read_only_calls()
        verify_calls = [c for c in self.calls() if c != ["version"] and c[8] == "verify-flash"]
        self.assertEqual(verify_calls, [["--chip", "esp32s3", "--port", self.port, "--before", "no-reset", "--after",
                                         "no-reset", "verify-flash", "--flash-mode", "keep", "--flash-freq", "keep",
                                         "--flash-size", "keep", "0x0", str(self.image)]])

    def test_the_device_is_checked_before_the_verification(self):
        self.verified()
        subs = [c[8] if c != ["version"] else "version" for c in self.calls()]
        last_verify = len(subs) - 1 - subs[::-1].index("verify-flash")
        self.assertEqual(subs[last_verify - 3:last_verify], ["flash-id", "get-security-info", "read-flash-status"])

    def test_missing_image_is_refused(self):
        code, result, _ = self.verify()
        self.assert_refused(code, result, "can't be read")
        self.assertEqual(self.calls()[-1][8], "read-flash")  # only identify's table read: no device contact

    def test_truncated_image_is_refused(self):
        self.read_flash()
        with open(self.image, "r+b") as f:
            f.truncate(FLASH_BYTES - 4096)
        code, result, _ = self.verify()
        self.assert_refused(code, result, f"not {FLASH_BYTES}")

    def test_image_of_another_size_is_refused(self):
        self.image.write_bytes(synthetic_flash() * 2)  # a 16 MB part read whole
        code, result, _ = self.verify()
        self.assert_refused(code, result, f"not {FLASH_BYTES}")

    def test_symlinked_image_is_refused(self):
        self.image.symlink_to(self.flash)
        code, result, _ = self.verify()
        self.assert_refused(code, result, "not a regular file")

    def test_image_with_another_partition_table_is_refused(self):
        other = bytearray(synthetic_flash())
        other[0x8000:0x9000] = b"\xff" * 0x1000
        self.image.write_bytes(bytes(other))
        code, result, _ = self.verify()
        self.assert_refused(code, result, "not the one identify read")

    def test_failed_verification_is_refused(self):
        self.read_flash()
        with open(self.image, "r+b") as f:  # the read returned one wrong byte
            f.seek(0x400000)
            f.write(b"\x5a")
        code, result, _ = self.verify()
        self.assert_refused(code, result, "doesn't match the image")
        self.assertIn("verify-flash", [c[8] for c in self.calls() if c != ["version"]])

    def test_verification_without_the_success_line_is_refused(self):
        self.read_flash()
        self.env["FAKE_VERIFY_SILENT"] = "1"
        code, result, _ = self.verify()
        self.assert_refused(code, result, "not counted as verified")

    def test_image_changed_during_verification_is_refused(self):
        self.read_flash()
        self.env["FAKE_TOUCH_IMAGE"] = "1"
        code, result, _ = self.verify()
        self.assert_refused(code, result, "changed during the verification")

    def test_wrong_device_is_refused_before_any_verification(self):
        self.read_flash()
        self.env["FAKE_MAC"] = OTHER_MAC
        code, result, _ = self.verify()
        self.assert_refused(code, result, "not the target's")
        self.assertNotIn("verify-flash", [c[8] for c in self.calls() if c != ["version"]])

    def test_deny_listed_device_is_refused(self):
        self.read_flash()
        self.deny.write_text(TARGET_MAC + "\n")
        code, result, _ = self.verify()
        self.assert_refused(code, result, "deny list")
        self.assertNotIn("verify-flash", [c[8] for c in self.calls() if c != ["version"]])

    def test_no_device_on_the_port_records_nothing(self):
        self.read_flash()
        self.env["FAKE_FAIL_ON"] = "verify-flash"
        code, result, err = self.verify()
        self.assertEqual(code, 5)
        self.assertIsNone(result)
        self.assertIn("Nothing was recorded", err)
        self.assertFalse(self.record.exists())

    def test_existing_record_is_never_replaced(self):
        self.verified()
        before = self.record.read_bytes()
        calls = len(self.calls())
        self.image.chmod(0o600)
        code, _, err = self.verify()
        self.assertEqual(code, 2)
        self.assertIn("never replaced", err)
        self.assertEqual(self.record.read_bytes(), before)
        self.assertEqual(len(self.calls()), calls, "an existing record stops verify before any device contact")

    def test_record_appearing_during_the_verification_is_kept(self):
        self.read_flash()
        self.env["FAKE_CREATE"] = str(self.record)
        code, _, err = self.verify()
        self.assertEqual(code, 2)
        self.assertIn("never replaced", err)
        self.assertEqual(self.record.read_text(), '{"planted": true}')
        self.assertEqual([p.name for p in self.ev.iterdir() if p.name.endswith(".tmp")], [])

    def test_malformed_target_record_is_a_usage_error(self):
        self.read_flash()
        self.target.chmod(0o600)
        self.target.write_text('{"version": 1, "command": "identify", "ok": true}')
        code, _, err = self.verify()
        self.assertEqual(code, 2)
        self.assertIn("not a target record", err)
        self.assertFalse(self.record.exists())

    def test_unset_port_is_a_usage_error(self):
        self.read_flash()
        calls = len(self.calls())
        code, _, err = self.verify(port="")
        self.assertEqual(code, 2)
        self.assertFalse(self.record.exists())
        self.assertEqual(len(self.calls()), calls)

    def test_a_port_that_does_not_exist_is_a_usage_error(self):
        self.read_flash()
        calls = len(self.calls())
        code, _, err = self.verify(port=str(self.dir / "cu.usbmodem-gone"))
        self.assertEqual(code, 2)
        self.assertIn("does not exist", err)
        self.assertFalse(self.record.exists())
        self.assertEqual(len(self.calls()), calls, "esptool must never look for a device on its own")

    def test_a_device_check_failure_records_nothing(self):
        self.read_flash()
        self.env["FAKE_FAIL_ON"] = "flash-id"
        code, result, err = self.verify()
        self.assertEqual(code, 5)
        self.assertIsNone(result)
        self.assertFalse(self.record.exists())
        self.assertNotIn("verify-flash", [c[8] for c in self.calls() if c != ["version"]])

    def test_another_esptool_version_is_refused_before_device_contact(self):
        self.read_flash()
        self.env["FAKE_VERSION"] = "4.8.1"
        calls = len(self.calls())
        code, result, _ = self.verify()
        self.assert_refused(code, result, "not 5.4.0")
        self.assertEqual(self.calls()[calls:], [["version"]])

    def test_evidence_inside_a_git_work_tree_is_refused(self):
        for marker in ("dir", "file"):  # a checkout's .git folder, or a worktree's .git file
            with self.subTest(marker=marker):
                git = self.ev / ".git"
                git.mkdir() if marker == "dir" else git.write_text("gitdir: /elsewhere\n")
                self.read_flash()
                calls = len(self.calls())
                code, result, _ = self.verify()
                self.assert_refused(code, result, "git work tree")
                self.assertEqual(len(self.calls()), calls)
                git.rmdir() if marker == "dir" else git.unlink()
                self.image.chmod(0o600)
                self.image.unlink()

    def assert_located_refusal(self, code, result, *paths):
        """Refused before any device contact, each of `paths` named as inside a work tree, nothing recorded."""
        self.assertEqual(code, 1, result)
        for path in paths:
            self.assertTrue(any(str(path) in r and "git work tree" in r for r in result["refusals"]),
                            (path, result["refusals"]))
        self.assertEqual(self.calls()[-1][8], "read-flash", "only identify's table read: no device contact")

    def test_evidence_reached_through_a_symlink_into_a_git_work_tree_is_refused(self):
        ev = self.evidence_folder_through_a_symlink_into(self.checkout())
        shutil.copyfile(self.target, ev / "target.json")
        shutil.copyfile(self.flash, ev / "factory-flash.bin")
        code, result, _ = self.verify(target=ev / "target.json", image=ev / "factory-flash.bin",
                                      out=ev / "factory-backup.json")
        self.assert_located_refusal(code, result, ev / "target.json", ev / "factory-flash.bin",
                                    ev / "factory-backup.json")
        self.assertFalse((ev / "factory-backup.json").exists())

    def test_evidence_reached_through_a_checkout_is_refused(self):
        # The files are outside, but the path through the checkout goes when the checkout does.
        link = self.checkout() / "evidence"
        link.symlink_to(self.ev, target_is_directory=True)
        self.read_flash()
        code, result, _ = self.verify(target=link / "target.json", image=link / "factory-flash.bin",
                                      out=link / "factory-backup.json")
        self.assert_located_refusal(code, result, link / "target.json", link / "factory-flash.bin",
                                    link / "factory-backup.json")
        self.assertFalse(self.record.exists())

    def test_a_target_record_inside_a_git_work_tree_is_refused(self):
        target = self.checkout() / "target.json"
        shutil.copyfile(self.target, target)
        self.read_flash()
        code, result, _ = self.verify(target=target)
        self.assert_located_refusal(code, result, target)
        self.assertEqual(len(result["refusals"]), 1, "the image and the record are outside")
        self.assertFalse(self.record.exists())

    def test_an_unwritable_evidence_folder_gives_exit_4_and_no_record(self):
        self.read_flash()
        self.ev.chmod(0o500)
        try:
            code, result, err = self.verify()
        finally:
            self.ev.chmod(0o700)
        self.assertEqual(code, 4, err)
        self.assertIsNone(result)
        self.assertIn("Nothing was recorded", err)
        self.assertFalse(self.record.exists())


class RequireTest(BackupTest):
    def setUp(self):
        super().setUp()
        self.verified()
        self.calls_before = len(self.calls())

    def tearDown(self):
        self.assertEqual(len(self.calls()), self.calls_before, "require must never talk to the device")
        super().tearDown()

    def rewrite(self, path, data):
        path.chmod(0o600)
        path.write_bytes(data) if isinstance(data, bytes) else path.write_text(data)

    def edit_record(self, change):
        record = json.loads(self.record.read_text())
        change(record)
        self.rewrite(self.record, json.dumps(record))

    def assert_require_refused(self, text, **kwargs):
        code, result, err = self.require(**kwargs)
        self.assertEqual(code, 1, err)
        self.assertFalse(result["ok"])
        self.assertTrue(any(text in r for r in result["refusals"]), result["refusals"])
        self.assertIn("REFUSED:", err)

    def test_valid_evidence_passes(self):
        code, result, err = self.require()
        self.assertEqual(code, 0, err)
        self.assertTrue(result["ok"])
        self.assertEqual(result["mac"], TARGET_MAC)
        self.assertEqual(result["image"]["sha256"], hashlib.sha256(self.flash.read_bytes()).hexdigest())
        self.assertIn("require: OK", err)

    def test_missing_record_is_refused(self):
        self.assert_require_refused("no readable backup record", record=self.ev / "absent.json")

    def test_missing_image_is_refused(self):
        self.assert_require_refused("can't be read", image=self.ev / "absent.bin")

    def test_truncated_image_is_refused(self):
        self.image.chmod(0o600)
        with open(self.image, "r+b") as f:
            f.truncate(FLASH_BYTES - 1)
        self.assert_require_refused(f"not {FLASH_BYTES}")

    def test_modified_image_is_refused(self):
        data = bytearray(self.image.read_bytes())
        data[FLASH_BYTES - 1] ^= 0xFF
        self.rewrite(self.image, bytes(data))
        self.assert_require_refused("not the recorded one")

    def test_replaced_image_is_refused(self):
        self.rewrite(self.image, synthetic_flash(b"another device"))
        self.assert_require_refused("not the recorded one")

    def test_record_for_another_target_is_refused(self):
        def other_device(r):  # a consistent record, but of another device
            r["mac"] = OTHER_MAC
            r["verification"]["device_at_verification"]["macs"] = [OTHER_MAC]
        self.edit_record(other_device)
        self.assert_require_refused("another device")

    def test_replaced_target_record_is_refused(self):
        target = json.loads(self.target.read_text())
        target["device"]["port"] = "/dev/cu.usbmodem-other"
        self.rewrite(self.target, json.dumps(target, indent=2))
        self.assert_require_refused("not the one the backup was verified against")

    def test_target_record_of_another_device_is_refused(self):
        target = json.loads(self.target.read_text())
        target["mac"] = OTHER_MAC
        self.rewrite(self.target, json.dumps(target))
        self.assert_require_refused("another device")

    def test_malformed_target_record_is_refused(self):
        self.rewrite(self.target, "not json")
        self.assert_require_refused("cannot read the target record")

    def test_failed_verification_record_is_refused(self):
        self.edit_record(lambda r: r["verification"].update(result="Verification failed (digest mismatch)."))
        self.assert_require_refused("no successful verification")

    def test_record_that_is_not_ok_is_refused(self):
        self.edit_record(lambda r: r.update(ok=1))
        self.assert_require_refused("doesn't say the backup was verified")

    def test_malformed_record_is_refused(self):
        self.rewrite(self.record, '{"version": 1, "command": "factory-backup"')
        self.assert_require_refused("no readable backup record")

    def test_record_that_is_not_an_object_is_refused(self):
        self.rewrite(self.record, "[]")
        self.assert_require_refused("not a JSON object")

    def test_incomplete_records_are_refused(self):
        cases = {
            "mac": "names no target MAC",
            "target_record_sha256": "no target record digest",
            "image": "has no image",
            "verification": "no successful verification",
            "command": "not a backup record",
            "version": "not a backup record",
            "ok": "doesn't say the backup was verified",
        }
        original = self.record.read_text()
        for key, text in cases.items():
            with self.subTest(key=key):
                self.rewrite(self.record, original)
                self.edit_record(lambda r, key=key: r.pop(key))
                self.assert_require_refused(text)

    def test_incomplete_image_entries_are_refused(self):
        cases = {"bytes": "image length", "sha256": "no image sha256",
                 "partition_table_sha256": "no image partition_table_sha256"}
        original = self.record.read_text()
        for key, text in cases.items():
            with self.subTest(key=key):
                self.rewrite(self.record, original)
                self.edit_record(lambda r, key=key: r["image"].pop(key))
                self.assert_require_refused(text)

    def test_record_claiming_another_length_is_refused(self):
        self.edit_record(lambda r: r["image"].update(bytes=FLASH_BYTES - 4096))
        self.assert_require_refused("image length")

    def test_record_with_a_boolean_length_is_refused(self):
        self.edit_record(lambda r: r["image"].update(bytes=True))
        self.assert_require_refused("image length")

    def test_record_with_a_float_length_is_refused(self):
        self.edit_record(lambda r: r["image"].update(bytes=float(FLASH_BYTES)))
        self.assert_require_refused("image length")

    def test_record_with_another_version_is_refused(self):
        for version in (True, 2, "1", 1.0):
            with self.subTest(version=version):
                original = self.record.read_text()
                self.edit_record(lambda r, v=version: r.update(version=v))
                self.assert_require_refused("not a backup record")
                self.rewrite(self.record, original)

    def test_record_verified_on_another_device_is_refused(self):
        self.edit_record(lambda r: r["verification"]["device_at_verification"].update(macs=[OTHER_MAC]))
        self.assert_require_refused("not of the device it names")

    def test_record_without_the_verified_device_is_refused(self):
        self.edit_record(lambda r: r["verification"].pop("device_at_verification"))
        self.assert_require_refused("not of the device it names")

    def test_record_with_another_method_is_refused(self):
        self.edit_record(lambda r: r["verification"].update(method="shasum of the file"))
        self.assert_require_refused("no successful verification")

    def test_backup_inside_a_git_work_tree_is_refused(self):
        (self.ev / ".git").write_text("gitdir: /elsewhere\n")
        self.assert_require_refused("inside the git work tree")

    def later_session(self, root=None):
        """A later session's folder: session 1's target record copied in byte for byte (`BK` names self.ev)."""
        ev2 = (root or self.dir) / "session-2"
        ev2.mkdir()
        shutil.copyfile(self.target, ev2 / "target.json")
        return ev2

    def assert_located(self, *paths, **kwargs):
        code, result, err = self.require(**kwargs)
        self.assertEqual(code, 1, err)
        for path in paths:
            self.assertTrue(any(str(path) in r and "git work tree" in r for r in result["refusals"]),
                            (path, result["refusals"]))
        return result

    def test_a_later_session_checks_the_original_backup_in_place(self):
        code, result, err = self.require(target=self.later_session() / "target.json")
        self.assertEqual(code, 0, err)
        self.assertTrue(result["ok"])

    def test_a_later_session_folder_inside_a_git_work_tree_is_refused(self):
        target = self.later_session(self.checkout()) / "target.json"
        result = self.assert_located(target, target=target)
        self.assertEqual(len(result["refusals"]), 1, "the image and the record are outside")

    def test_a_backup_record_inside_a_git_work_tree_is_refused(self):
        record = self.checkout() / "factory-backup.json"
        shutil.copyfile(self.record, record)
        result = self.assert_located(record, record=record)
        self.assertEqual(len(result["refusals"]), 1, "the image and the target record are outside")

    def test_a_backup_image_inside_a_git_work_tree_is_refused(self):
        image = self.checkout() / "factory-flash.bin"
        shutil.copyfile(self.image, image)
        result = self.assert_located(image, image=image)
        self.assertEqual(len(result["refusals"]), 1, "the records are outside")

    def test_a_backup_reached_through_a_symlink_into_a_git_work_tree_is_refused(self):
        # BK looks external, but a symlinked folder in its path leads into a checkout.
        ev = self.evidence_folder_through_a_symlink_into(self.checkout())
        for name in ("factory-flash.bin", "factory-backup.json"):
            shutil.copy2(self.ev / name, ev / name)
        target = self.later_session() / "target.json"
        result = self.assert_located(ev / "factory-flash.bin", ev / "factory-backup.json", target=target,
                                     image=ev / "factory-flash.bin", record=ev / "factory-backup.json")
        self.assertEqual(len(result["refusals"]), 2, "the target record is outside")

    def test_a_backup_reached_through_a_checkout_is_refused(self):
        link = self.checkout() / "evidence"
        link.symlink_to(self.ev, target_is_directory=True)
        self.assert_located(link / "factory-flash.bin", link / "factory-backup.json", link / "target.json",
                            target=link / "target.json", image=link / "factory-flash.bin",
                            record=link / "factory-backup.json")

    def test_a_backup_reached_through_a_symlink_outside_any_checkout_passes(self):
        alias = self.dir / "alias"
        alias.symlink_to(self.ev, target_is_directory=True)
        code, result, err = self.require(target=alias / "target.json", image=alias / "factory-flash.bin",
                                         record=alias / "factory-backup.json")
        self.assertEqual(code, 0, err)
        self.assertTrue(result["ok"])

    def test_records_that_are_links_into_a_git_work_tree_are_refused(self):
        # The folder is outside; the target record and the backup record themselves are links to copies in a
        # checkout (they are read through links; the image never is: a linked image is refused as such).
        tree = self.checkout()
        ev2 = self.dir / "session-2"
        ev2.mkdir()
        for name in ("target.json", "factory-backup.json"):
            shutil.copy2(self.ev / name, tree / name)
            (ev2 / name).symlink_to(tree / name)
        result = self.assert_located(ev2 / "target.json", ev2 / "factory-backup.json", target=ev2 / "target.json",
                                     record=ev2 / "factory-backup.json")
        self.assertEqual(len(result["refusals"]), 2, "the image is outside")

    def test_relative_paths_from_inside_a_git_work_tree_are_refused(self):
        # Run from deep inside a checkout, through a link out of it to the real evidence.
        deep = self.checkout() / "a" / "b"
        deep.mkdir(parents=True)
        (deep / "evidence").symlink_to(self.ev, target_is_directory=True)
        code, result, err = self.run_backup("require", "--target", "evidence/target.json", "--image",
                                            "evidence/factory-flash.bin", "--record", "evidence/factory-backup.json",
                                            cwd=deep)
        self.assertEqual(code, 1, err)
        self.assertEqual(sum("git work tree" in r for r in result["refusals"]), 3, result["refusals"])

    def test_a_backup_reached_through_a_checkout_by_way_of_links_is_refused(self):
        # BK = <tmp>/ext/hop/out: `hop` links into the checkout, and `out` inside it links back to the evidence.
        # Neither the path as written nor where the files are lies in the checkout, but the path passes through it.
        tree = self.checkout()
        (tree / "sub").mkdir()
        (self.dir / "ext").mkdir()
        (self.dir / "ext" / "hop").symlink_to(tree / "sub", target_is_directory=True)
        (tree / "sub" / "out").symlink_to(self.ev, target_is_directory=True)
        bk = self.dir / "ext" / "hop" / "out"
        self.assert_located(bk / "target.json", bk / "factory-flash.bin", bk / "factory-backup.json",
                            target=bk / "target.json", image=bk / "factory-flash.bin", record=bk / "factory-backup.json")

    def test_a_folder_that_cant_be_searched_is_refused_the_same_way_on_every_python(self):
        # Before Python 3.13, Path.exists raised on EACCES (exit 4); os.path.exists answers False, and the
        # unreadable record is then refused (exit 1). Meaningful on /usr/bin/python3 (3.9) and CI's Python.
        locked = self.dir / "locked"
        locked.mkdir()
        locked.chmod(0)
        try:
            code, result, err = self.require(record=locked / "factory-backup.json")
        finally:
            locked.chmod(0o700)
        self.assertEqual(code, 1, err)
        self.assertTrue(any("no readable backup record" in r for r in result["refusals"]), result)

    def test_the_location_is_checked_before_the_contents(self):
        record = self.checkout() / "factory-backup.json"
        record.write_text("not json")
        result = self.assert_located(record, record=record)
        self.assertEqual(len(result["refusals"]), 1, "only the location: the contents aren't read")

    def test_record_without_the_verification_method_or_device_is_refused(self):
        record = json.loads(self.record.read_text())
        self.rewrite(self.record, json.dumps({k: record[k] for k in (
            "version", "command", "ok", "mac", "target_record_sha256", "image")} | {
            "verification": {"result": record["verification"]["result"]}}))
        self.assert_require_refused("no successful verification")

    def test_record_with_another_image_digest_is_refused(self):
        self.edit_record(lambda r: r["image"].update(sha256="0" * 64))
        self.assert_require_refused("not the recorded one")

    def image_with_another_table(self):
        """A full read whose table sector isn't the target's (say, taken after the game was written)."""
        data = bytearray(synthetic_flash())
        data[0x8000:0x9000] = b"\xff" * 0x1000
        self.rewrite(self.image, bytes(data))
        return hashlib.sha256(bytes(data)).hexdigest(), hashlib.sha256(b"\xff" * 0x1000).hexdigest()

    def test_record_edited_for_an_image_with_another_table_is_refused(self):
        image_sha, table_sha = self.image_with_another_table()
        self.edit_record(lambda r: r["image"].update(sha256=image_sha, partition_table_sha256=table_sha))
        self.assert_require_refused("the record's partition table is not the target's")

    def test_record_edited_for_another_image_naming_the_targets_table_is_refused(self):
        image_sha, _ = self.image_with_another_table()
        self.edit_record(lambda r: r["image"].update(sha256=image_sha))
        self.assert_require_refused("the backup image's partition table is not the recorded one")

    def test_record_with_another_partition_table_is_refused(self):
        self.edit_record(lambda r: r["image"].update(partition_table_sha256="0" * 64))
        self.assert_require_refused("partition table")

    def test_a_consistent_fabrication_passes_because_nothing_is_signed(self):
        # The documented limit (trusted operator): require checks that the files agree, not who made them.
        # All three made by hand, from nothing identify or verify wrote and with no device, pass.
        made = self.dir / "made"
        made.mkdir()
        image = synthetic_flash(b"not read from any device")
        (made / "factory-flash.bin").write_bytes(image)
        table = hashlib.sha256(image[0x8000:0x9000]).hexdigest()
        target = json.dumps({"version": 1, "command": "identify", "ok": True, "mac": OTHER_MAC,
                             "device": {"partition_table_sha256": table}}).encode()
        (made / "target.json").write_bytes(target)
        (made / "factory-backup.json").write_text(json.dumps({
            "version": 1, "command": "factory-backup", "ok": True, "mac": OTHER_MAC,
            "target_record_sha256": hashlib.sha256(target).hexdigest(),
            "image": {"bytes": FLASH_BYTES, "sha256": hashlib.sha256(image).hexdigest(),
                      "partition_table_sha256": table},
            "verification": {"method": factory_backup.VERIFY_METHOD, "result": factory_backup.VERIFY_OK,
                             "device_at_verification": {"macs": [OTHER_MAC]}}}))
        code, result, err = self.require(target=made / "target.json", image=made / "factory-flash.bin",
                                         record=made / "factory-backup.json")
        self.assertEqual(code, 0, err)
        self.assertTrue(result["ok"])


class OutsideTest(unittest.TestCase):
    """`outside`: the runbook's check of EVROOT and COPY before anything is written there, by require's rule."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.tree = self.dir / "checkout"
        self.tree.mkdir()
        (self.tree / ".git").write_text("gitdir: /elsewhere\n")  # git itself can't open this one
        self.out = self.dir / "Backups"
        self.out.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def outside(self, *paths):
        proc = subprocess.run([sys.executable, "-I", str(BACKUP), "outside", *map(str, paths)], capture_output=True,
                              text=True)
        return proc.returncode, json.loads(proc.stdout) if proc.stdout.strip() else None, proc.stderr

    def assert_refused(self, code, result, err, *paths):
        self.assertEqual(code, 1, err)
        self.assertFalse(result["ok"])
        self.assertEqual(len(result["refusals"]), len(paths), result["refusals"])
        for path in paths:
            self.assertTrue(any(str(path) in r and "git work tree" in r for r in result["refusals"]), result)
        self.assertIn("REFUSED:", err)

    def test_folders_outside_any_checkout_pass(self):
        code, result, err = self.outside(self.out, self.out / "not-made-yet")
        self.assertEqual(code, 0, err)
        self.assertTrue(result["ok"])
        self.assertIn("outside: OK", err)

    def test_a_folder_in_a_checkout_git_cant_open_is_refused(self):
        code, result, err = self.outside(self.tree / "private" / "evidence")
        self.assert_refused(code, result, err, self.tree / "private" / "evidence")

    def test_a_folder_reached_through_a_link_into_a_checkout_is_refused(self):
        (self.out / "Tandem").symlink_to(self.tree, target_is_directory=True)
        code, result, err = self.outside(self.out / "Tandem" / "hardware-session-1")
        self.assert_refused(code, result, err, self.out / "Tandem" / "hardware-session-1")

    def test_a_folder_reached_through_a_checkout_is_refused(self):
        (self.tree / "evidence").symlink_to(self.out, target_is_directory=True)
        code, result, err = self.outside(self.tree / "evidence")
        self.assert_refused(code, result, err, self.tree / "evidence")

    def test_only_the_paths_inside_are_named(self):
        code, result, err = self.outside(self.out, self.tree / "spare", self.out / "copies")
        self.assert_refused(code, result, err, self.tree / "spare")

    def test_a_checkout_itself_and_a_link_to_it_are_refused(self):
        (self.out / "to-checkout").symlink_to(self.tree, target_is_directory=True)
        for path in (self.tree, self.out / "to-checkout"):
            with self.subTest(path=path):
                code, result, err = self.outside(path)
                self.assert_refused(code, result, err, path)

    def test_dotdot_is_taken_where_the_links_lead(self):
        # `hop` leads into the checkout, so hop/../.. passes through it: refused, though abspath would
        # collapse the path to one outside. And `side` leads elsewhere, so side/../checkout is not the checkout
        # beside it: allowed, though abspath would make it the checkout.
        (self.dir / "ext").mkdir()
        (self.tree / "sub").mkdir()
        (self.dir / "ext" / "hop").symlink_to(self.tree / "sub", target_is_directory=True)
        through = self.dir / "ext" / "hop" / ".." / ".." / "Backups"
        code, result, err = self.outside(through)
        self.assert_refused(code, result, err, through)
        (self.dir / "elsewhere" / "y").mkdir(parents=True)
        (self.dir / "side").symlink_to(self.dir / "elsewhere" / "y", target_is_directory=True)
        code, result, err = self.outside(self.dir / "side" / ".." / "checkout" / "evidence")
        self.assertEqual(code, 0, err)

    def test_relative_and_option_like_paths_are_usage_errors(self):
        # Only absolute paths: a relative one would be judged from wherever the shell happens to be, and
        # argparse would take one that starts with -h as a request for help (exit 0, nothing checked).
        for path in ("", "evidence", "-h/x", "-hfoo", "--help"):
            with self.subTest(path=path):
                code, result, _ = self.outside(path)
                self.assertEqual(code, 2)
                self.assertIsNone(result)

    def test_a_dangling_git_link_is_not_a_work_tree(self):
        # As git sees it ("not a git repository"): nothing there that git worktree remove or git clean acts on.
        (self.out / ".git").symlink_to(self.dir / "gone")
        code, result, err = self.outside(self.out / "Tandem")
        self.assertEqual(code, 0, err)

    def test_no_path_is_a_usage_error(self):
        code, result, _ = self.outside()
        self.assertEqual(code, 2)
        self.assertIsNone(result)


class CoreDirEsptoolTest(BackupTest):
    """Without --esptool, the gate and the backup both run the esptool in $PLATFORMIO_CORE_DIR."""

    def run_without_esptool_flag(self, script, *args):
        proc = subprocess.run([sys.executable, "-I", str(script), *args], capture_output=True, text=True, env=self.env)
        return proc.returncode, proc.stderr

    def test_both_use_the_core_dirs_esptool(self):
        core = self.dir / "shared-core"
        tool = core / "packages" / "tool-esptool" / "esptool"
        tool.parent.mkdir(parents=True)
        shutil.copy2(self.esptool, tool)
        self.env["PLATFORMIO_CORE_DIR"] = str(core)
        self.read_flash()
        code, err = self.run_without_esptool_flag(GATE, "check", "--port", self.port, "--target", str(self.target))
        self.assertEqual(code, 0, err)
        code, err = self.run_without_esptool_flag(BACKUP, "verify", "--port", self.port, "--target", str(self.target),
                                                  "--image", str(self.image), "--out", str(self.record))
        self.assertEqual(code, 0, err)
        self.assertTrue(self.record.exists())

    def test_a_core_dir_without_esptool_stops_both(self):
        self.env["PLATFORMIO_CORE_DIR"] = str(self.dir / "empty-core")
        self.read_flash()
        calls = len(self.calls())
        code, err = self.run_without_esptool_flag(GATE, "check", "--port", self.port, "--target", str(self.target))
        self.assertEqual(code, 3, err)
        self.assertIn("empty-core", err)
        code, err = self.run_without_esptool_flag(BACKUP, "verify", "--port", self.port, "--target", str(self.target),
                                                  "--image", str(self.image), "--out", str(self.record))
        self.assertEqual(code, 3, err)
        self.assertFalse(self.record.exists())
        self.assertEqual(len(self.calls()), calls)

if __name__ == "__main__":
    unittest.main()

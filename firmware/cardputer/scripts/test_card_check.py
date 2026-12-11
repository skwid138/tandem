#!/usr/bin/env python3
"""Tests for card_check.py with synthetic `diskutil info -plist` output (no disk is touched).

The keys are the ones diskutil prints on macOS (checked against `diskutil
info -plist disk0` and `/` on the development Mac, 2026-12-10). What a card
reader or a built-in SD slot reports is [I] until seen on hardware.

Run: python3 -I firmware/cardputer/scripts/test_card_check.py
"""

import json
import plistlib
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
SCRIPT = HERE / "card_check.py"

ROOT = {"DeviceIdentifier": "disk3s1s1", "ParentWholeDisk": "disk3",
        "APFSPhysicalStores": [{"APFSPhysicalStore": "disk0s2"}], "Internal": True}

USB_READER = {"DeviceIdentifier": "disk4", "DeviceNode": "/dev/disk4", "WholeDisk": True, "RemovableMedia": True,
              "Removable": True, "Ejectable": True, "Internal": False, "BusProtocol": "USB",
              "MediaName": "SD Card Reader", "TotalSize": 31_914_983_424}
BUILT_IN_SLOT = dict(USB_READER, BusProtocol="Secure Digital", Internal=True, MediaName="SDXC Card")
INTERNAL_SSD = {"DeviceIdentifier": "disk0", "DeviceNode": "/dev/disk0", "WholeDisk": True, "RemovableMedia": False,
                "Removable": False, "Ejectable": False, "Internal": True, "BusProtocol": "Apple Fabric",
                "MediaName": "APPLE SSD", "TotalSize": 2_001_111_162_880}
USB_SSD = dict(USB_READER, RemovableMedia=False, Removable=False, MediaName="External SSD")


def run(disk, info, root=ROOT):
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp) / "disk.plist"
        r = Path(tmp) / "root.plist"
        d.write_bytes(plistlib.dumps(info))
        r.write_bytes(plistlib.dumps(root))
        proc = subprocess.run([sys.executable, "-I", str(SCRIPT), "--disk", disk, "--disk-plist", str(d),
                               "--root-plist", str(r)], capture_output=True, text=True)
    result = json.loads(proc.stdout) if proc.stdout.strip() else None
    return proc.returncode, result, proc.stderr


class CardCheckTest(unittest.TestCase):
    def assert_refused(self, info, text, disk="/dev/disk4", root=ROOT):
        code, result, _ = run(disk, info, root)
        self.assertEqual(code, 1)
        self.assertFalse(result["ok"])
        self.assertTrue(any(text in r for r in result["refusals"]), result["refusals"])

    def test_a_card_in_a_usb_reader_passes(self):
        code, result, err = run("/dev/disk4", USB_READER)
        self.assertEqual(code, 0, err)
        self.assertTrue(result["ok"])
        self.assertEqual(result["bus"], "USB")
        self.assertEqual(result["size_gb"], 31.9)
        self.assertIn("Check that against the card in your hand", err)

    def test_a_card_in_a_built_in_slot_passes(self):
        code, result, _ = run("/dev/disk4", BUILT_IN_SLOT)
        self.assertEqual(code, 0)
        self.assertTrue(result["internal"])

    def test_the_internal_ssd_is_refused(self):
        info = dict(INTERNAL_SSD, DeviceIdentifier="disk4")
        for text in ("not removable media", "not ejectable", "neither USB nor Secure Digital",
                     "internal disk that isn't an SD slot"):
            with self.subTest(text=text):
                self.assert_refused(info, text)

    def test_an_external_ssd_is_refused(self):
        self.assert_refused(USB_SSD, "not removable media")

    def test_each_rule_alone_refuses(self):
        cases = [
            (dict(USB_READER, WholeDisk=False), "not a whole disk"),
            (dict(USB_READER, RemovableMedia=False, Removable=False), "not removable media"),
            (dict(USB_READER, Ejectable=False), "not ejectable"),
            (dict(USB_READER, BusProtocol="Thunderbolt"), "neither USB nor Secure Digital"),
            (dict(USB_READER, Internal=True), "internal disk that isn't an SD slot"),
            (dict(USB_READER, TotalSize=0), "not that of an SD card"),
            (dict(USB_READER, TotalSize=2 * 1024**4 + 1), "not that of an SD card"),
            (dict(USB_READER, DeviceIdentifier="disk5"), "describes 'disk5'"),
        ]
        for info, text in cases:
            with self.subTest(text=text):
                self.assert_refused(info, text)

    def test_two_tib_exactly_is_allowed(self):
        code, _, _ = run("/dev/disk4", dict(USB_READER, TotalSize=2 * 1024**4))
        self.assertEqual(code, 0)

    def test_the_startup_disk_is_refused(self):
        startup = {"DeviceIdentifier": "disk4s1", "ParentWholeDisk": "disk4", "APFSPhysicalStores": []}
        self.assert_refused(USB_READER, "startup disk", root=startup)
        store = dict(ROOT, APFSPhysicalStores=[{"APFSPhysicalStore": "disk4s2"}])
        self.assert_refused(USB_READER, "startup disk", root=store)

    def test_only_whole_disk_nodes_are_accepted(self):
        for disk in ("/dev/disk4s1", "disk4", "/dev/rdisk4", "/dev/diskN", ""):
            with self.subTest(disk=disk):
                code, result, _ = run(disk, USB_READER)
                self.assertEqual(code, 2)
                self.assertIsNone(result)


if __name__ == "__main__":
    unittest.main(verbosity=1)

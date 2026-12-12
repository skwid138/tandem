#!/usr/bin/env python3
"""Tests for card_check.py against a fake diskutil (no disk is touched).

The fake is the only diskutil on PATH: it prints synthetic property lists and
logs every call, so the tests also check that the script only ever runs the
read-only verbs `info` and `list`. With no diskutil on PATH the script stops
(exit 3); it never falls back to the real one.

Key names: the `diskutil info -plist` keys of the internal SSD and of `/`
were checked against the development Mac on 2026-12-10. What a card reader
reports, and the `diskutil list -plist` keys beyond AllDisksAndPartitions,
DeviceIdentifier, Content and Partitions, are [I]/[?] until seen on
hardware; see card_check.py.

Run: python3 -I firmware/cardputer/scripts/test_card_check.py
"""

import hashlib
import json
import os
import plistlib
import stat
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
              "MediaName": "SD Card Reader", "IORegistryEntryName": "SD Card Reader Media", "MediaType": "Generic",
              "DeviceBlockSize": 512, "Content": "FDisk_partition_scheme", "TotalSize": 31_914_983_424,
              "Size": 31_914_983_424}
BUILT_IN_SLOT = dict(USB_READER, BusProtocol="Secure Digital", Internal=True, MediaName="SDXC Card")
INTERNAL_SSD = {"DeviceIdentifier": "disk4", "DeviceNode": "/dev/disk4", "WholeDisk": True, "RemovableMedia": False,
                "Removable": False, "Ejectable": False, "Internal": True, "BusProtocol": "Apple Fabric",
                "MediaName": "APPLE SSD", "TotalSize": 2_001_111_162_880}
USB_SSD = dict(USB_READER, RemovableMedia=False, Removable=False, MediaName="External SSD")

CARD_PARTITION = {"Content": "Windows_FAT_32", "DeviceIdentifier": "disk4s1", "Size": 31_910_789_120,
                  "VolumeName": "NO NAME", "MountPoint": "/Volumes/NO NAME",
                  "VolumeUUID": "0E239BC6-F960-3107-89CF-1C97F78BB46B",
                  "DiskUUID": "0D7A6B39-01A5-4C3F-9E21-6A1E2F3C4D5E"}
CARD_ENTRY = {"Content": "FDisk_partition_scheme", "DeviceIdentifier": "disk4", "OSInternal": False,
              "Size": 31_914_983_424, "Partitions": [CARD_PARTITION]}
STICK_ENTRY = {"Content": "FDisk_partition_scheme", "DeviceIdentifier": "disk5", "OSInternal": False,
               "Size": 32_015_679_488, "Partitions": []}


def listing(*entries):
    """`diskutil list -plist external physical` with these whole disks."""
    return {"AllDisks": [e["DeviceIdentifier"] for e in entries], "AllDisksAndPartitions": list(entries),
            "VolumesFromDisks": [], "WholeDisks": [e["DeviceIdentifier"] for e in entries]}


EMPTY = listing()
WITH_CARD = listing(CARD_ENTRY)

FAKE_DISKUTIL = r'''
import json, os, sys
args = sys.argv[1:]
with open(os.environ["FAKE_LOG"], "a") as f:
    f.write(json.dumps(args) + "\n")
if os.environ.get("FAKE_CREATE"):
    with open(os.environ["FAKE_CREATE"], "w") as f:
        f.write("{}")
if os.environ.get("FAKE_FAIL") == args[0]:
    print("Could not find disk", file=sys.stderr); sys.exit(1)
if args == ["list", "-plist", "external", "physical"]:
    path = os.environ["FAKE_LIST"]
elif args == ["info", "-plist", "/"]:
    path = os.environ["FAKE_ROOT"]
elif len(args) == 3 and args[:2] == ["info", "-plist"] and args[2].startswith(os.environ.get("FAKE_VOLUMES", "-") + "/"):
    path = os.environ["FAKE_VOLUME"]
elif len(args) == 3 and args[:2] == ["info", "-plist"]:
    path = os.environ["FAKE_INFO"]
else:
    print("fake diskutil: unexpected " + " ".join(args), file=sys.stderr); sys.exit(9)
sys.stdout.buffer.write(open(path, "rb").read())
'''


class CardTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.bin = self.dir / "bin"
        self.bin.mkdir()
        tool = self.bin / "diskutil"
        tool.write_text(f"#!{sys.executable} -I\n{FAKE_DISKUTIL}")
        tool.chmod(tool.stat().st_mode | stat.S_IXUSR)
        self.log = self.dir / "diskutil-calls.jsonl"
        # The fake's folder is all of PATH: the real diskutil can't be found.
        self.env = {"PATH": str(self.bin), "FAKE_LOG": str(self.log)}
        self.record = self.dir / "card-target.json"
        self.set_plist("FAKE_ROOT", ROOT)
        self.set_plist("FAKE_INFO", USB_READER)
        self.set_plist("FAKE_LIST", WITH_CARD)
        self.before = self.write_plist("before.plist", EMPTY)
        self.after = self.write_plist("after.plist", WITH_CARD)

    def tearDown(self):
        self.tmp.cleanup()

    def write_plist(self, name, data):
        path = self.dir / name
        path.write_bytes(plistlib.dumps(data))
        return path

    def set_plist(self, var, data):
        self.env[var] = str(self.write_plist(var.lower() + ".plist", data))

    def run_script(self, *args):
        proc = subprocess.run([sys.executable, "-I", str(SCRIPT), *args], capture_output=True, text=True,
                              env=self.env)
        result = json.loads(proc.stdout) if proc.stdout.strip() else None
        return proc.returncode, result, proc.stderr

    def identify(self, before=None, after=None):
        return self.run_script("identify", "--before", str(before or self.before), "--after",
                               str(after or self.after), "--out", str(self.record))

    def check(self, disk="/dev/disk4", target=None):
        return self.run_script("check", "--disk", disk, "--target", str(target or self.record))

    def calls(self):
        if not self.log.exists():
            return []
        return [json.loads(line) for line in self.log.read_text().splitlines()]

    def assert_read_only(self):
        for call in self.calls():
            self.assertIn(call[:2], (["info", "-plist"], ["list", "-plist"]), call)

    def assert_refused(self, code, result, text):
        self.assertEqual(code, 1)
        self.assertFalse(result["ok"])
        self.assertTrue(any(text in r for r in result["refusals"]), result["refusals"])
        self.assert_read_only()


class IdentifyTest(CardTest):
    def test_the_one_new_disk_is_recorded(self):
        code, result, err = self.identify()
        self.assertEqual(code, 0, err)
        self.assertEqual(result["version"], 1)
        self.assertTrue(result["ok"])
        self.assertEqual(result["disk"], "/dev/disk4")
        self.assertEqual(result["bus"], "USB")
        self.assertEqual(result["size_gb"], 31.9)
        self.assertEqual(result["partitions"], [{"id": "disk4s1", "content": "Windows_FAT_32",
                                                 "volume_name": "NO NAME", "size_bytes": 31_910_789_120}])
        self.assertIn("Check that against the card in your hand", err)
        record = json.loads(self.record.read_text())
        self.assertEqual(record["disk"], "/dev/disk4")
        self.assertEqual(record["info"]["MediaName"], "SD Card Reader")
        self.assertIsNone(record["info"]["DeviceTreePath"])  # not printed: recorded as absent
        self.assertEqual(record["list"]["Partitions"][0]["VolumeUUID"], CARD_PARTITION["VolumeUUID"])
        self.assertNotIn("MountPoint", record["list"]["Partitions"][0])
        self.assertEqual(stat.S_IMODE(self.record.stat().st_mode), 0o600)
        self.assertEqual(self.calls(), [["info", "-plist", "/dev/disk4"], ["info", "-plist", "/"]])

    def test_a_card_in_a_built_in_slot_reported_external_passes(self):
        self.set_plist("FAKE_INFO", BUILT_IN_SLOT)
        code, result, _ = self.identify()
        self.assertEqual(code, 0)
        self.assertTrue(result["internal"])

    def test_other_external_disks_before_the_card_are_refused(self):
        # Review 4, R5: every other removable storage must be disconnected.
        before = self.write_plist("b.plist", listing(STICK_ENTRY))
        after = self.write_plist("a.plist", listing(CARD_ENTRY, STICK_ENTRY))
        code, result, _ = self.identify(before, after)
        self.assert_refused(code, result, "attached before the card went in (disk5)")
        self.assertFalse(self.record.exists())
        self.assertEqual(self.calls(), [])

    def test_the_card_already_in_before_is_refused(self):
        code, result, _ = self.identify(self.after, self.after)
        self.assert_refused(code, result, "attached before the card went in")
        self.assert_refused(code, result, "0 new external physical disk(s)")
        self.assertFalse(self.record.exists())

    def test_exactly_one_new_disk(self):
        for after, text in ((EMPTY, "0 new external physical disk(s)"),
                            (listing(CARD_ENTRY, STICK_ENTRY),
                             "2 new external physical disk(s) after the card went in (disk4, disk5)")):
            with self.subTest(text=text):
                code, result, _ = self.identify(after=self.write_plist("a.plist", after))
                self.assert_refused(code, result, text)
                self.assertFalse(self.record.exists())
        self.assertEqual(self.calls(), [])

    def test_the_disk_rules_still_refuse(self):
        cases = [
            (INTERNAL_SSD, "not removable media"),
            (INTERNAL_SSD, "neither USB nor Secure Digital"),
            (INTERNAL_SSD, "internal disk that isn't an SD slot"),
            (USB_SSD, "not removable media"),
            (dict(USB_READER, WholeDisk=False), "not a whole disk"),
            (dict(USB_READER, Ejectable=False), "not ejectable"),
            (dict(USB_READER, BusProtocol="Thunderbolt"), "neither USB nor Secure Digital"),
            (dict(USB_READER, Internal=True), "internal disk that isn't an SD slot"),
            (dict(USB_READER, TotalSize=0, Size=0), "not that of an SD card"),
            (dict(USB_READER, TotalSize=2 * 1024**4 + 1), "not that of an SD card"),
            (dict(USB_READER, DeviceIdentifier="disk5"), "describes 'disk5'"),
        ]
        for info, text in cases:
            with self.subTest(text=text):
                self.set_plist("FAKE_INFO", info)
                code, result, _ = self.identify()
                self.assert_refused(code, result, text)
                self.assertFalse(self.record.exists())

    def test_two_tib_exactly_is_allowed(self):
        self.set_plist("FAKE_INFO", dict(USB_READER, TotalSize=2 * 1024**4))
        code, _, _ = self.identify()
        self.assertEqual(code, 0)

    def test_the_startup_disk_is_refused(self):
        self.set_plist("FAKE_ROOT", {"DeviceIdentifier": "disk4s1", "ParentWholeDisk": "disk4",
                                     "APFSPhysicalStores": []})
        code, result, _ = self.identify()
        self.assert_refused(code, result, "startup disk")
        self.set_plist("FAKE_ROOT", dict(ROOT, APFSPhysicalStores=[{"APFSPhysicalStore": "disk4s2"}]))
        code, result, _ = self.identify()
        self.assert_refused(code, result, "startup disk")

    def test_an_existing_record_is_never_replaced(self):
        self.record.write_text("{}")
        code, result, err = self.identify()
        self.assertEqual(code, 2)
        self.assertIsNone(result)
        self.assertIn("never replaced", err)
        self.assertEqual(self.record.read_text(), "{}")
        self.assertEqual(self.calls(), [])

    def test_a_symlinked_record_is_never_followed(self):
        # Follow-up review, F5: refused before diskutil runs; nothing is written through the link.
        target = self.dir / "elsewhere.json"
        self.record.symlink_to(target)
        code, result, err = self.identify()
        self.assertEqual(code, 2)
        self.assertIsNone(result)
        self.assertIn("never replaced", err)
        self.assertFalse(target.exists())
        self.assertEqual(self.calls(), [])

    def test_a_record_that_appears_during_the_reads_is_never_replaced(self):
        # A clean usage refusal, not a traceback after diskutil ran.
        self.env["FAKE_CREATE"] = str(self.record)
        code, result, err = self.identify()
        self.assertEqual(code, 2, err)
        self.assertIsNone(result)
        self.assertIn("never replaced", err)
        self.assertNotIn("Traceback", err)
        self.assertEqual(self.record.read_text(), "{}")

    def test_bad_listings_are_usage_errors(self):
        bad = self.dir / "bad.plist"
        for content in (b"", b"not a plist", plistlib.dumps(USB_READER), plistlib.dumps([]),
                        plistlib.dumps({"AllDisksAndPartitions": [{"DeviceIdentifier": "disk4s1"}]}),
                        plistlib.dumps({"AllDisksAndPartitions": [CARD_ENTRY, CARD_ENTRY]})):
            for option in ("before", "after"):
                with self.subTest(content=content[:30], option=option):
                    bad.write_bytes(content)
                    code, result, _ = self.identify(**{option: bad})
                    self.assertEqual(code, 2)
                    self.assertIsNone(result)
        code, _, _ = self.identify(before=self.dir / "missing.plist")
        self.assertEqual(code, 2)
        self.assertEqual(self.calls(), [])
        self.assertFalse(self.record.exists())

    def test_diskutil_failure_records_nothing(self):
        self.env["FAKE_FAIL"] = "info"
        code, result, _ = self.identify()
        self.assertEqual(code, 5)
        self.assertIsNone(result)
        self.assertFalse(self.record.exists())

    def test_diskutil_missing(self):
        self.env["PATH"] = str(self.dir / "empty")
        code, result, err = self.identify()
        self.assertEqual(code, 3)
        self.assertIsNone(result)
        self.assertIn("diskutil not found", err)
        self.assertFalse(self.record.exists())
        self.assertEqual(self.calls(), [])


class CheckTest(CardTest):
    def setUp(self):
        super().setUp()
        code, _, err = self.identify()
        self.assertEqual(code, 0, err)
        self.log.unlink()

    def test_the_identified_card_passes(self):
        code, result, err = self.check()
        self.assertEqual(code, 0, err)
        self.assertTrue(result["ok"])
        self.assertEqual(result["command"], "check")
        self.assertEqual(self.calls(), [["list", "-plist", "external", "physical"], ["info", "-plist", "/dev/disk4"],
                                        ["info", "-plist", "/"]])

    def test_a_change_of_mount_point_is_not_a_difference(self):
        unmounted = dict(CARD_PARTITION)
        del unmounted["MountPoint"]
        self.set_plist("FAKE_LIST", listing(dict(CARD_ENTRY, Partitions=[unmounted])))
        code, _, err = self.check()
        self.assertEqual(code, 0, err)

    def test_another_disk_named_by_hand_is_refused(self):
        # Review 4, R5: the unchanged script passed any removable USB disk DISK named.
        code, result, _ = self.check("/dev/disk5")
        self.assert_refused(code, result, "not the recorded disk /dev/disk4")
        self.assertEqual(self.calls(), [])

    def test_another_external_disk_attached_since_is_refused(self):
        self.set_plist("FAKE_LIST", listing(CARD_ENTRY, STICK_ENTRY))
        code, result, _ = self.check()
        self.assert_refused(code, result, "external physical disks now: disk4, disk5")

    def test_the_card_gone_is_refused(self):
        self.set_plist("FAKE_LIST", EMPTY)
        code, result, _ = self.check()
        self.assert_refused(code, result, "external physical disks now: none")

    def test_every_recorded_property_counts(self):
        info_changes = {
            "MediaName": "USB Flash Disk", "TotalSize": 32_015_679_488, "Size": 1, "BusProtocol": "Secure Digital",
            "IORegistryEntryName": "Mass Storage Device Media", "DeviceTreePath": "IODeviceTree:/somewhere",
            "MediaType": "Other", "DeviceBlockSize": 4096, "Content": "GUID_partition_scheme", "Internal": True,
            "DeviceNode": "/dev/disk4x",
        }
        for key, value in info_changes.items():
            with self.subTest(key=key):
                self.set_plist("FAKE_INFO", dict(USB_READER, **{key: value}))
                code, result, _ = self.check()
                self.assert_refused(code, result, f"info {key} was")
        self.set_plist("FAKE_INFO", USB_READER)
        part_changes = {"VolumeUUID": "11111111-2222-3333-4444-555555555555", "DiskUUID": "x", "Size": 1,
                        "VolumeName": "TANDEM", "Content": "Windows_NTFS", "DeviceIdentifier": "disk4s2"}
        for key, value in part_changes.items():
            with self.subTest(partition_key=key):
                changed = dict(CARD_PARTITION, **{key: value})
                self.set_plist("FAKE_LIST", listing(dict(CARD_ENTRY, Partitions=[changed])))
                code, result, _ = self.check()
                self.assert_refused(code, result, "listing Partitions was")
        for name, entry in (("no partition", dict(CARD_ENTRY, Partitions=[])),
                            ("whole size", dict(CARD_ENTRY, Size=1)),
                            ("scheme", dict(CARD_ENTRY, Content="GUID_partition_scheme"))):
            with self.subTest(entry=name):
                self.set_plist("FAKE_LIST", listing(entry))
                code, result, _ = self.check()
                self.assert_refused(code, result, "listing ")

    def test_the_disk_rules_still_refuse(self):
        # The recorded identifier now naming the Mac's own disk: refused for that too, not only as a difference.
        self.set_plist("FAKE_INFO", INTERNAL_SSD)
        code, result, _ = self.check()
        self.assert_refused(code, result, "not removable media")
        self.set_plist("FAKE_INFO", USB_READER)
        self.set_plist("FAKE_ROOT", {"DeviceIdentifier": "disk4s1", "ParentWholeDisk": "disk4"})
        code, result, _ = self.check()
        self.assert_refused(code, result, "startup disk")

    def test_bad_disk_arguments_are_usage_errors(self):
        for disk in ("/dev/disk4s1", "disk4", "/dev/rdisk4", "/dev/diskN", ""):
            with self.subTest(disk=disk):
                code, result, _ = self.check(disk)
                self.assertEqual(code, 2)
                self.assertIsNone(result)
        self.assertEqual(self.calls(), [])

    def test_bad_records_are_usage_errors(self):
        good = json.loads(self.record.read_text())
        bad = self.dir / "bad.json"
        variants = ["", "[]", json.dumps(dict(good, ok=False)), json.dumps(dict(good, command="check")),
                    json.dumps(dict(good, version=2)), json.dumps(dict(good, disk="/dev/disk4s1")),
                    json.dumps(dict(good, info={})), json.dumps({k: v for k, v in good.items() if k != "list"}),
                    json.dumps(dict(good, list={"DeviceIdentifier": "disk4"}))]
        for content in variants:
            with self.subTest(content=content[:40]):
                bad.write_text(content)
                code, result, _ = self.check(target=bad)
                self.assertEqual(code, 2)
                self.assertIsNone(result)
        self.assertEqual(self.calls(), [])

    def test_diskutil_failures(self):
        for verb in ("list", "info"):
            with self.subTest(verb=verb):
                self.env["FAKE_FAIL"] = verb
                code, result, _ = self.check()
                self.assertEqual(code, 5)
                self.assertIsNone(result)
        del self.env["FAKE_FAIL"]
        self.set_plist("FAKE_LIST", {"nothing": True})
        code, _, _ = self.check()
        self.assertEqual(code, 5)


# The volume check accepts only a volume mounted at /Volumes/<name>. A test
# can't mount one, so this runner points VOLUMES at a scratch folder and
# treats its subfolders as mounted, as test_card_manifest.py does.
RUNNER = ("import os, sys; sys.path.insert(0, sys.argv[1]); import card_check as m; m.VOLUMES = sys.argv[2]; "
          "real = os.path.ismount; os.path.ismount = lambda p: (os.path.dirname(p) == m.VOLUMES and os.path.isdir(p)) "
          "or real(p); sys.exit(m.main(sys.argv[3:]))")


class VolumeTest(CardTest):
    """Closeout review N5: before the Mac writes to the card, the mounted
    volume must be on the identified card."""

    def setUp(self):
        super().setUp()
        self.assertEqual(self.identify()[0], 0)
        self.volumes = Path(os.path.realpath(self.dir)) / "Volumes"
        self.card = self.volumes / "TANDEM"
        self.card.mkdir(parents=True)
        self.env["FAKE_VOLUMES"] = str(self.volumes)
        self.volume_info = {"DeviceIdentifier": "disk4s1", "ParentWholeDisk": "disk4", "MountPoint": str(self.card),
                            "FilesystemType": "msdos", "FilesystemPersonality": "MS-DOS FAT32"}
        self.set_plist("FAKE_VOLUME", self.volume_info)
        self.log.unlink(missing_ok=True)

    def volume(self, *extra, card=None):
        proc = subprocess.run([sys.executable, "-I", "-c", RUNNER, str(HERE), str(self.volumes), "volume", "--card",
                               str(self.card if card is None else card), "--target", str(self.record), *extra],
                              capture_output=True, text=True, env=self.env)
        result = json.loads(proc.stdout) if proc.stdout.strip() else None
        return proc.returncode, result, proc.stderr

    def manifest(self, digest):
        # card_manifest.py's own format: entries keyed by path.
        path = self.dir / f"manifest-{digest[:8]}.json"
        path.write_text(json.dumps({"version": 1, "kind": "tandem-card-manifest", "entries": {
            "tandem": {"type": "dir"}, "tandem-sentinel.txt": {"type": "file", "size": 9, "sha256": digest}}}))
        return str(path)

    def test_a_manifest_made_by_card_manifest_is_read(self):
        # The review of f6db740 found card_ok refusing every real card: the
        # test's manifest wasn't card_manifest.py's. This one is made by it.
        (self.card / "tandem").mkdir()
        (self.card / "tandem-sentinel.txt").write_text("0123abcd\n")
        out = self.dir / "real-manifest.json"
        runner = ("import os, sys; sys.path.insert(0, sys.argv[1]); import card_manifest as m; m.VOLUMES = sys.argv[2]; "
                  "real = os.path.ismount; os.path.ismount = lambda p: (os.path.dirname(p) == m.VOLUMES and "
                  "os.path.isdir(p)) or real(p); sys.exit(m.main(sys.argv[3:]))")
        made = subprocess.run([sys.executable, "-I", "-c", runner, str(HERE), str(self.volumes), "create", "--card",
                               str(self.card), "--out", str(out)], capture_output=True, text=True)
        self.assertEqual(made.returncode, 0, made.stderr)
        code, result, err = self.volume("--manifest", str(out))
        self.assertEqual(code, 0, err)
        (self.card / "tandem-sentinel.txt").write_text("another\n")
        code, result, _ = self.volume("--manifest", str(out))
        self.assert_refused(code, result, "not the recorded one")

    def test_exfat_is_not_fat(self):
        # The device's FatFs has no exFAT (FF_FS_EXFAT 0). Either way diskutil
        # may say so: by type alone, or by name alone.
        base = {k: v for k, v in self.volume_info.items() if not k.startswith("Filesystem")}
        for described in ({"FilesystemType": "exfat"}, {"FilesystemPersonality": "ExFAT"},
                          {"FilesystemName": "ExFAT", "FilesystemUserVisibleName": "ExFAT"}):
            self.set_plist("FAKE_VOLUME", dict(base, **described))
            code, result, _ = self.volume()
            self.assert_refused(code, result, "not a FAT file system")

    def test_the_identified_card_passes(self):
        code, result, err = self.volume()
        self.assertEqual(code, 0, err)
        self.assertTrue(result["ok"])
        self.assertEqual(result["disk"], "/dev/disk4")
        self.assert_read_only()

    def test_a_card_reinserted_under_another_identifier_passes(self):
        # Re-insertion and erase change the identifier and partitions, not the device.
        self.set_plist("FAKE_INFO", dict(USB_READER, DeviceIdentifier="disk6", DeviceNode="/dev/disk6"))
        self.set_plist("FAKE_LIST", listing(dict(CARD_ENTRY, DeviceIdentifier="disk6", Partitions=[])))
        self.set_plist("FAKE_VOLUME", dict(self.volume_info, ParentWholeDisk="disk6"))
        code, result, err = self.volume()
        self.assertEqual(code, 0, err)

    def test_another_device_is_refused(self):
        self.set_plist("FAKE_INFO", dict(USB_READER, MediaName="Flash Drive"))
        code, result, _ = self.volume()
        self.assert_refused(code, result, "info MediaName was")

    def test_a_second_external_disk_is_refused(self):
        self.set_plist("FAKE_LIST", listing(CARD_ENTRY, STICK_ENTRY))
        code, result, _ = self.volume()
        self.assert_refused(code, result, "only disk4 may be attached")

    def test_a_volume_that_is_not_fat_is_refused(self):
        self.set_plist("FAKE_VOLUME", dict(self.volume_info, FilesystemType="apfs", FilesystemPersonality="APFS"))
        code, result, _ = self.volume()
        self.assert_refused(code, result, "not a FAT file system")

    def test_an_unknown_file_system_is_refused(self):
        info = {k: v for k, v in self.volume_info.items() if not k.startswith("Filesystem")}
        self.set_plist("FAKE_VOLUME", info)
        code, result, _ = self.volume()
        self.assert_refused(code, result, "not a FAT file system")

    def test_a_volume_on_the_startup_disk_is_refused(self):
        self.set_plist("FAKE_VOLUME", dict(self.volume_info, ParentWholeDisk="disk3"))
        self.set_plist("FAKE_INFO", dict(USB_READER, DeviceIdentifier="disk3", DeviceNode="/dev/disk3"))
        self.set_plist("FAKE_LIST", listing(dict(CARD_ENTRY, DeviceIdentifier="disk3")))
        code, result, _ = self.volume()
        self.assert_refused(code, result, "this is the startup disk")

    def test_a_mount_point_diskutil_does_not_confirm_is_refused(self):
        self.set_plist("FAKE_VOLUME", dict(self.volume_info, MountPoint="/Volumes/OTHER"))
        code, result, _ = self.volume()
        self.assert_refused(code, result, "mounted at")

    def test_a_path_that_is_not_a_volume_is_a_usage_error(self):
        sub = self.card / "tandem"
        sub.mkdir()
        for path in (sub, self.dir, ""):
            code, _, err = self.volume(card=path)
            self.assertEqual(code, 2, path)
            self.assertIn("is not a volume mounted at", err)
        self.assertEqual(self.calls(), [])

    def test_the_recorded_sentinel_passes_and_any_other_is_refused(self):
        (self.card / "tandem-sentinel.txt").write_text("0123abcd\n")
        good = hashlib.sha256(b"0123abcd\n").hexdigest()
        self.assertEqual(self.volume("--manifest", self.manifest(good))[0], 0)
        code, result, _ = self.volume("--manifest", self.manifest("0" * 64))
        self.assert_refused(code, result, "not the recorded one")
        (self.card / "tandem-sentinel.txt").unlink()
        code, result, _ = self.volume("--manifest", self.manifest(good))
        self.assert_refused(code, result, "is missing")

    def test_a_manifest_without_a_sentinel_is_a_usage_error(self):
        path = self.dir / "empty.json"
        for entries in ({}, {"tandem-sentinel.txt": {"type": "dir"}}):
            path.write_text(json.dumps({"version": 1, "kind": "tandem-card-manifest", "entries": entries}))
            code, _, err = self.volume("--manifest", str(path))
            self.assertEqual(code, 2, entries)
            self.assertIn("records no tandem-sentinel.txt", err)


if __name__ == "__main__":
    unittest.main(verbosity=1)

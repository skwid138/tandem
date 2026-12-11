#!/usr/bin/env python3
"""Tests for card_manifest.py on scratch folders standing in for the SD card (no disk is touched).

Run: python3 -I firmware/cardputer/scripts/test_card_manifest.py
"""

import contextlib
import hashlib
import io
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
SCRIPT = HERE / "card_manifest.py"
sys.path.insert(0, str(HERE))
import card_manifest  # noqa: E402

CONTENT = {
    "tandem/adventures/example/adventure.toml": b'format = 1\nid = "example"\n',
    "tandem/adventures/example/archivist.toml": b'id = "archivist"\n',
    "tandem/adventures/example/gardener.toml": b'id = "gardener"\n',
    "tandem-sentinel.txt": b"0123456789abcdef0123456789abcdef\n",
}


# The script only accepts a volume mounted at /Volumes/<name>. A test can't
# mount one, so this runner points VOLUMES at a scratch folder and treats its
# subfolders as mounted; nothing else about the script changes.
RUNNER = ("import os, sys; sys.path.insert(0, sys.argv[1]); import card_manifest as m; m.VOLUMES = sys.argv[2]; "
          "real = os.path.ismount; os.path.ismount = lambda p: (os.path.dirname(p) == m.VOLUMES and os.path.isdir(p)) "
          "or real(p); "
          "sys.exit(m.main(sys.argv[3:]))")


class ManifestTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(os.path.realpath(self.tmp.name))
        self.volumes = self.dir / "Volumes"
        self.card = self.volumes / "TANDEM"
        self.card.mkdir(parents=True)
        for rel, data in CONTENT.items():
            self.put(rel, data)
        self.manifest = self.dir / "card-manifest-before.json"

    def tearDown(self):
        self.tmp.cleanup()

    def put(self, rel, data=b"x"):
        path = self.card / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def run_script(self, *args, cwd=None):
        """The script as the runbook runs it, with self.volumes standing in for /Volumes."""
        proc = subprocess.run([sys.executable, "-I", "-c", RUNNER, str(HERE), str(self.volumes), *args],
                              capture_output=True, text=True, cwd=cwd)
        result = json.loads(proc.stdout) if proc.stdout.strip() else None
        return proc.returncode, result, proc.stderr

    def run_real_script(self, *args):
        """The unmodified script, from an empty working folder (an accepted empty --card would walk only that)."""
        cwd = self.dir / "cwd"
        cwd.mkdir(exist_ok=True)
        proc = subprocess.run([sys.executable, "-I", str(SCRIPT), *args], capture_output=True, text=True, cwd=cwd)
        result = json.loads(proc.stdout) if proc.stdout.strip() else None
        return proc.returncode, result, proc.stderr

    def create(self, out=None):
        return self.run_script("create", "--card", str(self.card), "--out", str(out or self.manifest))

    def compare(self, before=None):
        return self.run_script("compare", "--card", str(self.card), "--before", str(before or self.manifest))

    def created(self):
        code, result, err = self.create()
        self.assertEqual(code, 0, err)
        return result

    def assert_finding(self, kind, path):
        code, result, _ = self.compare()
        self.assertEqual(code, 1)
        self.assertFalse(result["ok"])
        found = [c["path"] for c in result["changed"]] if kind == "changed" else result[kind]
        self.assertIn(path, found, result)
        return result


class CreateTest(ManifestTest):
    def test_every_file_and_folder_is_recorded(self):
        result = self.created()
        self.assertEqual(result["version"], 1)
        self.assertEqual((result["files"], result["dirs"]), (4, 3))
        self.assertEqual(result["bytes"], sum(len(d) for d in CONTENT.values()))
        manifest = json.loads(self.manifest.read_text())
        entries = manifest["entries"]
        self.assertEqual(entries["tandem"], {"type": "dir"})
        sentinel = entries["tandem-sentinel.txt"]
        self.assertEqual(sentinel["size"], 33)
        self.assertEqual(sentinel["sha256"], hashlib.sha256(CONTENT["tandem-sentinel.txt"]).hexdigest())
        self.assertEqual(stat.S_IMODE(self.manifest.stat().st_mode), 0o600)

    def test_a_manifest_is_never_replaced(self):
        self.manifest.write_text("{}")
        code, result, err = self.create()
        self.assertEqual(code, 2)
        self.assertIsNone(result)
        self.assertIn("never replaced", err)
        self.assertEqual(self.manifest.read_text(), "{}")

    def test_a_symlinked_manifest_is_never_followed(self):
        target = self.dir / "elsewhere.json"
        self.manifest.symlink_to(target)
        code, result, err = self.create()
        self.assertEqual(code, 2)
        self.assertIsNone(result)
        self.assertIn("never replaced", err)
        self.assertFalse(target.exists())

    def test_the_card_must_be_a_mounted_volume(self):
        # Review 5, F3: an empty CARD gave --card "", which walked the current folder.
        for card in ("", ".", str(self.card), str(self.dir / "missing"), str(self.card / "tandem-sentinel.txt")):
            for command, extra in (("create", ["--out", str(self.manifest)]),
                                   ("compare", ["--before", str(self.manifest)])):
                with self.subTest(card=card, command=command):
                    code, result, err = self.run_real_script(command, "--card", card, *extra)
                    self.assertEqual(code, 2, err)
                    self.assertIsNone(result)
                    self.assertIn("not a volume mounted at /Volumes", err)
        self.assertFalse(self.manifest.exists())
        for card in (self.volumes / "missing", self.card / "tandem-sentinel.txt", self.dir):
            with self.subTest(runner_card=card.name):
                code, _, _ = self.run_script("create", "--card", str(card), "--out", str(self.manifest))
                self.assertEqual(code, 2)
        # Empty even when the working folder is itself a mounted volume.
        code, _, _ = self.run_script("create", "--card", "", "--out", str(self.manifest), cwd=self.card)
        self.assertEqual(code, 2)
        self.assertFalse(self.manifest.exists())

    def test_macos_metadata_is_left_out_by_exact_name(self):
        for rel in (".fseventsd/fseventsd-uuid", ".Spotlight-V100/Store-V2/x", ".Trashes/501/x",
                    ".TemporaryItems/x", "._.Trashes", ".DS_Store", "._.DS_Store", "tandem/.DS_Store",
                    "tandem/adventures/._.DS_Store"):
            self.put(rel)
        for rel in ("tandem/.fseventsd", "tandem/._adventure.toml", "._tandem", ".hidden", ".Trashes2"):
            self.put(rel)
        self.created()
        entries = json.loads(self.manifest.read_text())["entries"]
        for rel in (".fseventsd", ".Spotlight-V100", ".Trashes", ".TemporaryItems", "._.Trashes", ".DS_Store",
                    "._.DS_Store", "tandem/.DS_Store", "tandem/adventures/._.DS_Store"):
            self.assertNotIn(rel, entries)
        for rel in ("tandem/.fseventsd", "tandem/._adventure.toml", "._tandem", ".hidden", ".Trashes2"):
            self.assertIn(rel, entries)

    def test_symbolic_links_are_recorded_not_followed(self):
        outside = self.dir / "outside"
        outside.mkdir()
        (outside / "big.bin").write_bytes(b"y" * 10)
        os.symlink(outside, self.card / "link")
        self.created()
        entries = json.loads(self.manifest.read_text())["entries"]
        self.assertEqual(entries["link"], {"type": "symlink", "target": str(outside)})
        self.assertNotIn("link/big.bin", entries)


class CompareTest(ManifestTest):
    def setUp(self):
        super().setUp()
        self.created()

    def test_an_untouched_card_passes(self):
        code, result, err = self.compare()
        self.assertEqual(code, 0, err)
        self.assertTrue(result["ok"])
        self.assertEqual(result["unchanged"], 7)
        self.assertEqual((result["changed"], result["added"], result["removed"]), ([], [], []))

    def test_changes_in_saves_are_listed_not_judged(self):
        self.put("tandem/saves/example/slot0/archivist.sav", b"save 1")
        self.put("tandem/saves/example/slot1/archivist.sav", b"save 2")
        self.put("tandem/saves/_diag/selftest.bin", b"diag")
        code, result, err = self.compare()
        self.assertEqual(code, 0, err)
        self.assertEqual([s["path"] for s in result["saves"]], [
            "tandem/saves/_diag/selftest.bin", "tandem/saves/example/slot0/archivist.sav",
            "tandem/saves/example/slot1/archivist.sav"])
        self.assertIn("sha256", result["saves"][0])

    def test_saves_present_at_create_may_change_or_go(self):
        self.put("tandem/saves/example/slot0/archivist.sav", b"old")
        manifest = self.dir / "with-saves.json"
        self.create(manifest)
        self.put("tandem/saves/example/slot0/archivist.sav", b"new")
        (self.card / "tandem/saves/example/slot0/archivist.sav").unlink()
        code, _, err = self.compare(manifest)
        self.assertEqual(code, 0, err)

    def test_same_size_content_change_is_found(self):
        # Review 4, R7: stage 8's `ls -A` of the card root couldn't see this.
        self.put("tandem/adventures/example/adventure.toml", b'format = 2\nid = "example"\n')
        result = self.assert_finding("changed", "tandem/adventures/example/adventure.toml")
        self.assertNotEqual(result["changed"][0]["before"]["sha256"], result["changed"][0]["now"]["sha256"])

    def test_a_change_past_the_first_hash_chunk_is_found(self):
        big = self.dir / "big.json"
        self.put("firmware.bin", b"\0" * (card_manifest.CHUNK + 10))
        self.create(big)
        self.put("firmware.bin", b"\0" * (card_manifest.CHUNK + 9) + b"\1")
        code, result, _ = self.compare(big)
        self.assertEqual(code, 1)
        self.assertEqual([c["path"] for c in result["changed"]], ["firmware.bin"])

    def test_an_unrelated_file_changed_is_found(self):
        self.put("tandem-sentinel.txt", b"another card's sentinel..........\n")
        self.assert_finding("changed", "tandem-sentinel.txt")

    def test_additions_outside_saves_are_found(self):
        for rel in ("tandem/adventures/example/extra.toml", "LAUNCHER.CFG", "tandem/savesX/a.sav",
                    "tandem/._adventures", "tandem/.fseventsd"):
            with self.subTest(rel=rel):
                path = self.put(rel)
                self.assert_finding("added", rel)
                path.unlink()
        (self.card / "newdir").mkdir()
        self.assert_finding("added", "newdir")

    def test_removals_are_found(self):
        (self.card / "tandem-sentinel.txt").unlink()
        self.assert_finding("removed", "tandem-sentinel.txt")

    def test_a_removed_empty_folder_is_found(self):
        (self.card / "empty").mkdir()
        manifest = self.dir / "with-empty.json"
        self.create(manifest)
        (self.card / "empty").rmdir()
        code, result, _ = self.compare(manifest)
        self.assertEqual(code, 1)
        self.assertEqual(result["removed"], ["empty"])

    def test_a_type_change_is_found(self):
        (self.card / "tandem-sentinel.txt").unlink()
        (self.card / "tandem-sentinel.txt").mkdir()
        self.assert_finding("changed", "tandem-sentinel.txt")

    def test_metadata_appearing_later_is_not_a_change(self):
        for rel in (".fseventsd/x", ".Spotlight-V100/y", ".DS_Store", "tandem/adventures/.DS_Store",
                    ".Trashes/501/z", "._.Trashes"):
            self.put(rel)
        code, result, err = self.compare()
        self.assertEqual(code, 0, err)
        self.assertIn(".fseventsd", result["excluded"])

    def test_bad_manifests_are_usage_errors(self):
        good = json.loads(self.manifest.read_text())
        bad = self.dir / "bad.json"
        for content in ("", "[]", json.dumps(dict(good, version=2)), json.dumps(dict(good, kind="other")),
                        json.dumps(dict(good, entries=[])), json.dumps(dict(good, entries={"a": {"type": "x"}}))):
            with self.subTest(content=content[:30]):
                bad.write_text(content)
                code, result, _ = self.compare(bad)
                self.assertEqual(code, 2)
                self.assertIsNone(result)
        code, _, _ = self.compare(self.dir / "missing.json")
        self.assertEqual(code, 2)

    def test_an_unreadable_card_is_exit_5(self):
        # In process: a permission error can't be produced reliably for every user (root reads anything).
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(card_manifest, "sha256", side_effect=PermissionError("denied")), \
                mock.patch.object(card_manifest, "VOLUMES", str(self.volumes)), \
                mock.patch.object(card_manifest.os.path, "ismount", lambda p: True), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = card_manifest.main(["compare", "--card", str(self.card), "--before", str(self.manifest)])
        self.assertEqual(code, 5)
        self.assertEqual(out.getvalue(), "")
        self.assertIn("cannot read", err.getvalue())


class RuleTest(unittest.TestCase):
    def test_only_a_volume_under_volumes_is_a_card(self):
        # Never through the CLI: a regression would walk the whole disk.
        for path in ("/", "/Volumes", "/System/Volumes/Data", "/tmp", ""):
            with self.subTest(path=path):
                self.assertFalse(card_manifest.is_card_volume(path))
        with mock.patch.object(card_manifest.os.path, "ismount", lambda p: True):
            self.assertTrue(card_manifest.is_card_volume("/Volumes/TANDEM"))
            self.assertTrue(card_manifest.is_card_volume("/Volumes/TANDEM/"))
            self.assertFalse(card_manifest.is_card_volume("/Volumes/TANDEM/tandem"))
            self.assertFalse(card_manifest.is_card_volume("/Users/TANDEM"))
        with mock.patch.object(card_manifest.os.path, "ismount", lambda p: False):
            self.assertFalse(card_manifest.is_card_volume("/Volumes/TANDEM"))

    def test_expected_changes_are_tandem_saves_only(self):
        for rel in ("tandem/saves", "tandem/saves/a", "tandem/saves/_diag/b"):
            self.assertTrue(card_manifest.is_expected_change(rel), rel)
        for rel in ("tandem", "tandem/savesX", "tandem/adventures/saves", "saves", "x/tandem/saves"):
            self.assertFalse(card_manifest.is_expected_change(rel), rel)


if __name__ == "__main__":
    unittest.main(verbosity=1)

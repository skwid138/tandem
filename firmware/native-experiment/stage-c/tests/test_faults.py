"""The package faults d2.package.* applies to a card (stagec.PACKAGE_FAULTS): each changes the
part of the card it names and nothing else, so each case's error is the one it claims to test.
A synthetic package stands in for a compiled one: only the header fields the faults read
(the global block's offset and size) matter."""

import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import fixture  # noqa: E402
import stagec  # noqa: E402

GLOBAL_AT, GLOBAL_BYTES, FILE_BYTES = 64, 1000, 6000


def package(seed):
    data = bytearray((seed * 7 + i * 13) % 251 for i in range(FILE_BYTES))
    data[0:8] = b"TNDMPKG\0"
    data[8:10] = (2).to_bytes(2, "little")
    data[10:12] = (2).to_bytes(2, "little")
    data[16:20] = FILE_BYTES.to_bytes(4, "little")
    data[20:24] = GLOBAL_AT.to_bytes(4, "little")
    data[24:28] = GLOBAL_BYTES.to_bytes(4, "little")
    return bytes(data)


class Faults(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.folder = self.tmp.name
        self.files = {"r1.tpk": package(1), "r2.tpk": package(2),
                      "adventure.toml": fixture.fullsize("fullsize_24k")["files"]["adventure.toml"].encode()}
        for name, data in self.files.items():
            with open(os.path.join(self.folder, name), "wb") as f:
                f.write(data)

    def tearDown(self):
        self.tmp.cleanup()

    def after(self, fault):
        fault(self.folder)
        out = {}
        for name in sorted(os.listdir(self.folder)):
            with open(os.path.join(self.folder, name), "rb") as f:
                out[name] = f.read()
        return out

    def changed_bytes(self, before, after):
        self.assertEqual(len(before), len(after))
        return [i for i in range(len(before)) if before[i] != after[i]]

    def only_r1_changed(self, out):
        self.assertLessEqual(set(out), set(self.files))
        for name in ("r2.tpk", "adventure.toml"):
            self.assertEqual(out[name], self.files[name], name)

    def test_every_fault_has_a_distinct_name_and_a_message(self):
        names = [n for n, _, _ in stagec.PACKAGE_FAULTS]
        self.assertEqual(len(names), len(set(names)))
        self.assertTrue(all(says for _, _, says in stagec.PACKAGE_FAULTS))

    def test_truncated_keeps_the_first_half(self):
        out = self.after(stagec.fault_truncated)
        self.only_r1_changed(out)
        self.assertEqual(out["r1.tpk"], self.files["r1.tpk"][:FILE_BYTES // 2])

    def test_the_header_byte_is_in_the_reserved_bytes_under_the_header_crc(self):
        out = self.after(stagec.fault_header_byte)
        self.only_r1_changed(out)
        self.assertEqual(self.changed_bytes(self.files["r1.tpk"], out["r1.tpk"]), [50])

    def test_the_index_byte_is_inside_the_global_block(self):
        out = self.after(stagec.fault_index_byte)
        self.only_r1_changed(out)
        [at] = self.changed_bytes(self.files["r1.tpk"], out["r1.tpk"])
        self.assertTrue(GLOBAL_AT <= at < GLOBAL_AT + GLOBAL_BYTES, at)

    def test_the_scene_byte_is_after_the_global_block(self):
        out = self.after(stagec.fault_scene_byte)
        self.only_r1_changed(out)
        [at] = self.changed_bytes(self.files["r1.tpk"], out["r1.tpk"])
        self.assertTrue(GLOBAL_AT + GLOBAL_BYTES < at < FILE_BYTES, at)

    def test_missing_removes_r1_alone(self):
        out = self.after(stagec.fault_missing)
        self.assertNotIn("r1.tpk", out)
        self.only_r1_changed(out)

    def test_the_format_faults_change_one_header_field(self):
        out = self.after(stagec.fault_newer_format)
        self.assertEqual(self.changed_bytes(self.files["r1.tpk"], out["r1.tpk"]), [10])
        self.assertGreater(int.from_bytes(out["r1.tpk"][10:12], "little"), 2)

    def test_the_older_format_is_container_version_one(self):
        out = self.after(stagec.fault_older_format)
        self.assertEqual(self.changed_bytes(self.files["r1.tpk"], out["r1.tpk"]), [8])
        self.assertEqual(int.from_bytes(out["r1.tpk"][8:10], "little"), 1)

    def test_other_role_puts_r2_in_r1s_place(self):
        out = self.after(stagec.fault_other_role)
        self.assertEqual(out["r1.tpk"], self.files["r2.tpk"])
        self.assertEqual(out["r2.tpk"], self.files["r2.tpk"])

    def test_other_start_changes_r1s_start_alone(self):
        out = self.after(stagec.fault_other_start)
        before = self.files["adventure.toml"].decode().splitlines()
        after = out["adventure.toml"].decode().splitlines()
        diff = [(a, b) for a, b in zip(before, after) if a != b]
        self.assertEqual(diff, [('start = "chamber_00"', 'start = "chamber_01"')])
        self.assertEqual(after[after.index('start = "chamber_01"') + 1], 'file = "r1.toml"')
        for name in ("r1.tpk", "r2.tpk"):
            self.assertEqual(out[name], self.files[name])

    def test_other_start_refuses_an_adventure_it_doesnt_recognise(self):
        with open(os.path.join(self.folder, "adventure.toml"), "w", encoding="utf-8") as f:
            f.write('format = 1\nid = "x"\n')
        with self.assertRaises(RuntimeError):
            stagec.fault_other_start(self.folder)


class OtherVersion(unittest.TestCase):
    def test_the_title_edit_touches_one_scene_title(self):
        files = fixture.fullsize("fullsize_24k")["files"]
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "r1.toml"), "w", encoding="utf-8") as f:
                f.write(files["r1.toml"])
            stagec.edit_cut_title(d, "chamber_04")
            with open(os.path.join(d, "r1.toml"), encoding="utf-8") as f:
                after = f.read().splitlines()
        before = files["r1.toml"].splitlines()
        diff = [(i, a, b) for i, (a, b) in enumerate(zip(before, after)) if a != b]
        self.assertEqual(len(diff), 1)
        i, a, b = diff[0]
        self.assertEqual(before[i - 1], "[scenes.chamber_04]")
        self.assertEqual(b, a.replace('title = "The ', 'title = "The Other ', 1))


if __name__ == "__main__":
    unittest.main()

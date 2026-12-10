#!/usr/bin/env python3
"""Tests for image_check.py, on synthetic images, maps and nm output.

    python3 -I firmware/cardputer/scripts/test_image_check.py
"""

import hashlib
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import image_check  # noqa: E402

BUDGET = 0x200000


def make_image(
    magic=0xE9,
    chip_id=9,
    flash_size_code=3,
    first_load=0x3C000020,
    desc_magic=0xABCD5432,
    hash_appended=1,
    payload=4000,
    corrupt_checksum=False,
    corrupt_hash=False,
    trailing=b"",
):
    """A minimal ESP-IDF app image: header, one segment starting with an app
    descriptor, padding, checksum byte and (optionally) the SHA-256."""
    desc = struct.pack("<I", desc_magic) + bytes(12) + b"0.1.0".ljust(32, b"\0") + b"tandem".ljust(32, b"\0")
    desc += bytes(32) + b"v5.5.5".ljust(32, b"\0")  # time+date, idf_ver
    desc = desc.ljust(256, b"\0")
    seg = desc + bytes((i * 7) & 0xFF for i in range(payload))
    header = struct.pack("<BBBBI", magic, 1, 2, (flash_size_code << 4) | 0xF, 0x40375CA0)
    header += bytes([0xEE, 0, 0, 0]) + struct.pack("<HB", chip_id, 0) + bytes(8) + bytes([hash_appended])
    body = header + struct.pack("<II", first_load, len(seg)) + seg
    checksum = 0xEF
    for b in seg:
        checksum ^= b
    if corrupt_checksum:
        checksum ^= 0xFF
    body += bytes(15 - (len(body) % 16)) + bytes([checksum])
    if hash_appended:
        digest = hashlib.sha256(body).digest()
        if corrupt_hash:
            digest = bytes([digest[0] ^ 1]) + digest[1:]
        body += digest
    return body + trailing


class ImageChecks(unittest.TestCase):
    def failures(self, data, budget=BUDGET):
        return image_check.check_image(data, budget)[1]

    def test_valid_image_passes(self):
        facts, failures = image_check.check_image(make_image(), BUDGET)
        self.assertEqual(failures, [])
        self.assertEqual(facts["idf_version"], "v5.5.5")
        self.assertEqual(facts["slot_bytes"], 0x10000)

    def test_each_header_fault_fails(self):
        for kwargs, needle in [
            ({"magic": 0xE8}, "magic"),
            ({"chip_id": 0}, "chip id"),
            ({"flash_size_code": 4}, "flash size"),
            ({"first_load": 0x3FC88000}, "not in DROM"),
            ({"desc_magic": 0}, "app descriptor"),
            ({"hash_appended": 0}, "no SHA-256"),
            ({"corrupt_checksum": True}, "checksum"),
            ({"corrupt_hash": True}, "SHA-256 does not match"),
            ({"trailing": bytes(64)}, "after the image"),
        ]:
            with self.subTest(fault=kwargs):
                failures = self.failures(make_image(**kwargs))
                self.assertTrue(any(needle in f for f in failures), failures)

    def test_budget_is_checked_after_rounding_up_to_64k(self):
        image = make_image(payload=0x10000)  # just over 64 KiB
        self.assertEqual(self.failures(image, budget=0x20000), [])
        self.assertTrue(any("slot" in f for f in self.failures(image, budget=0x10000)))

    def test_truncated_image_fails_cleanly(self):
        image = make_image()
        for cut in (10, 40, len(image) // 2, len(image) - 1):
            with self.subTest(cut=cut):
                self.assertNotEqual(self.failures(image[:cut]), [])


MAP = """Archive member included to satisfy reference by file (symbol)

Cross Reference Table

Symbol                                            File
__wrap_esp_flash_write                            .pio/build/cardputer/src/flash_guard.cpp.o
                                                  libFrameworkArduino.a(x.o)
esp_flash_write                                   libspi_flash.a(esp_flash_api.c.obj)
esp_ota_begin                                     libapp_update.a(esp_ota_ops.c.obj)
                                                  libFoo.a(bar.o)
"""


class MapAudit(unittest.TestCase):
    def test_parse_cref(self):
        cref = image_check.parse_cref(MAP)
        self.assertEqual(cref["esp_ota_begin"], ["libapp_update.a(esp_ota_ops.c.obj)", "libFoo.a(bar.o)"])

    def test_guarded_function_with_a_caller_fails(self):
        text = MAP.replace(
            "esp_flash_write                                   libspi_flash.a(esp_flash_api.c.obj)\n",
            "esp_flash_write                                   libspi_flash.a(esp_flash_api.c.obj)\n"
            "                                                  libnvs_flash.a(nvs.o)\n",
        )
        _, failures = image_check.audit_map(text)
        self.assertTrue(any("esp_flash_write still has callers" in f for f in failures), failures)

    def test_missing_stub_fails(self):
        _, failures = image_check.audit_map(MAP)
        self.assertTrue(any("__wrap_esp_partition_write is not defined" in f for f in failures))
        self.assertFalse(any("__wrap_esp_flash_write is not" in f for f in failures))

    def test_map_without_cref_fails(self):
        _, failures = image_check.audit_map("no table here")
        self.assertEqual(len(failures), 1)

    def test_watched_symbols_are_reported(self):
        report, _ = image_check.audit_map(MAP)
        self.assertIn("esp_ota_begin", report["watched"])


class ElfAudit(unittest.TestCase):
    def test_forbidden_symbols_fail_and_watched_are_listed(self):
        nm = "\n".join(
            [
                "42000000 T esp_wifi_init",
                "42000010 T esp_ota_get_running_partition",
                "42000020 T __wrap_esp_flash_write",
                "         U esp_flash_write",  # undefined: not linked
                "42000030 T _ZN4chip3app15EventManagement11GetInstanceEv",
            ]
        )
        report, failures = image_check.audit_elf(nm)
        self.assertIn("esp_wifi_init is linked", failures)
        self.assertTrue(any(f.startswith("_ZN4chip") for f in failures))
        self.assertFalse(any(f.startswith("esp_flash_write ") for f in failures))
        self.assertIn("esp_ota_get_running_partition", report["linked_watched"])
        self.assertEqual(report["wrap_stubs"], ["__wrap_esp_flash_write"])

    def test_clean_image_passes(self):
        _, failures = image_check.audit_elf("42000000 T app_main\n42000010 T __wrap_nvs_flash_init\n")
        self.assertEqual(failures, [])


if __name__ == "__main__":
    unittest.main()

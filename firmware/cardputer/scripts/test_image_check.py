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
    payload=0x9000,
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


def make_big_image(at_0x8000=b"\x00\x00\x00", payload=0x9000):
    """An image long enough to have bytes at 0x8000, with chosen bytes there."""
    image = bytearray(make_image(payload=payload))
    image[0x8000 : 0x8000 + len(at_0x8000)] = at_0x8000
    # Re-seal: recompute the checksum and hash over the patched segment.
    return reseal(bytes(image))


def reseal(image):
    seg_len = struct.unpack_from("<I", image, 24 + 4)[0]
    seg = image[32 : 32 + seg_len]
    checksum = 0xEF
    for b in seg:
        checksum ^= b
    end = 32 + seg_len
    end += 15 - (end % 16)
    body = image[:end] + bytes([checksum])
    return body + hashlib.sha256(body).digest()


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

    def test_partition_table_magic_at_0x8000_fails(self):
        # Launcher takes a .bin with AA 50 at 0x8000 for a merged image (review 2, G3).
        self.assertEqual(self.failures(make_big_image(b"\x00\x00\x00")), [])
        failures = self.failures(make_big_image(b"\xaa\x50\x01"))
        self.assertTrue(any("0x8000" in f for f in failures), failures)

    def test_image_too_short_for_the_merged_image_test_fails(self):
        failures = self.failures(make_image(payload=0x7000))
        self.assertTrue(any("too short" in f for f in failures), failures)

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


class MapAuditReview2(unittest.TestCase):
    BASE = """Cross Reference Table

Symbol                                            File
__wrap_esp_flash_write                            .pio/build/cardputer/src/flash_guard.cpp.o
esp_flash_default_chip                            libspi_flash.a(esp_flash_spi_init.c.obj)
                                                  libspi_flash.a(esp_flash_api.c.obj)
                                                  libFrameworkArduino.a(Esp.cpp.o)
verifyRollbackLater                               .pio/build/cardputer/src/flash_guard.cpp.o
"""

    def failures(self, text):
        return image_check.audit_map(text)[1]

    def test_chip_driver_reference_outside_the_flash_libraries_fails(self):
        self.assertFalse(any("esp_flash_default_chip" in f for f in self.failures(self.BASE)))
        text = self.BASE.replace(
            "                                                  libFrameworkArduino.a(Esp.cpp.o)\n",
            "                                                  libFrameworkArduino.a(Esp.cpp.o)\n"
            "                                                  .pio/build/cardputer/src/main.cpp.o\n",
        )
        self.assertTrue(any("esp_flash_default_chip" in f and "main.cpp.o" in f for f in self.failures(text)))

    def test_rollback_hook_must_come_from_flash_guard(self):
        self.assertFalse(any("verifyRollbackLater" in f for f in self.failures(self.BASE)))
        text = self.BASE.replace(
            "verifyRollbackLater                               .pio/build/cardputer/src/flash_guard.cpp.o",
            "verifyRollbackLater                               libFrameworkArduino.a(esp32-hal-misc.c.o)",
        )
        self.assertTrue(any("verifyRollbackLater" in f for f in self.failures(text)))
        text = self.BASE.replace("verifyRollbackLater", "somethingElse")
        self.assertTrue(any("verifyRollbackLater" in f for f in self.failures(text)))

    def test_f_mkfs_is_guarded(self):
        self.assertIn("f_mkfs", image_check.GUARDED)
        self.assertTrue(any("__wrap_f_mkfs" in f for f in self.failures(self.BASE)))


class ElfAuditReview2(unittest.TestCase):
    def test_flash_writers_below_the_api_fail(self):
        for name in [
            "esp_rom_spiflash_erase_sector",
            "esp_rom_spiflash_write",
            "esp_rom_spiflash_write_encrypted",
            "esp_rom_spiflash_unlock",
            "esp_rom_spiflash_clear_bp",
            "_esp_rom_spiflash_erase_area",
            "SPIWrite",
            "SPIEraseSector",
            "SPIUnlock",
            "SPI_Write_Encrypt_Enable",
            "esp_flash_set_protected_region",
            "esp_flash_set_chip_write_protect",
            "esp_flash_set_io_mode",
            "esp_flash_init",
            "f_mkfs",
            "nvs_flash_init_partition",
            "nvs_flash_init_partition_ptr",
            "nvs_flash_secure_init",
            "nvs_flash_secure_init_partition",
            "_ZN11EEPROMClass5beginEj",
        ]:
            with self.subTest(name=name):
                _, failures = image_check.audit_elf(f"40000a44 A {name}\n")
                self.assertIn(f"{name} is linked", failures)

    def test_the_rom_symbols_a_normal_build_links_pass(self):
        nm = "\n".join(
            f"40000a44 A {n}"
            for n in [
                "esp_rom_spiflash_write_enable",
                "esp_rom_spiflash_wait_idle",
                "esp_rom_spiflash_config_param",
                "esp_rom_spiflash_config_readmode",
                "esp_rom_spiflash_config_clk",
                "esp_rom_spiflash_select_qio_pins",
                "esp_flash_init_default_chip",
                "esp_flash_init_main",
            ]
        )
        self.assertEqual(image_check.audit_elf(nm)[1], [])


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

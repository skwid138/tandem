#!/usr/bin/env python3
"""Tests for image_check.py, on synthetic images, maps and nm output.

    python3 -I firmware/cardputer/scripts/test_image_check.py
"""

import hashlib
import json
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import image_check  # noqa: E402

BUDGET = 0x200000
# Every real nm output defines these (image_check.SENTINEL_SYMBOLS).
SENTINELS = "42000000 T app_main\n40375290 T __wrap_esp_flash_write\n"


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
        self.assertEqual(image_check.audit_elf(SENTINELS + nm)[1], [])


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
        _, failures = image_check.audit_elf(SENTINELS + "42000010 T __wrap_nvs_flash_init\n")
        self.assertEqual(failures, [])

    def test_empty_or_stripped_nm_output_fails(self):
        # A stripped ELF: nm prints "no symbols" on stderr and nothing on stdout.
        for nm in ["", "\n", "         U app_main\n         U __wrap_esp_flash_write\n"]:
            with self.subTest(nm=nm):
                failures = image_check.audit_elf(nm)[1]
                self.assertTrue(any("can't be audited" in f for f in failures), failures)
        for sentinel in ["app_main", "__wrap_esp_flash_write"]:  # literal: dropping one from the gate fails here
            with self.subTest(sentinel=sentinel):
                nm = SENTINELS.replace(sentinel, "something_else")
                failures = image_check.audit_elf(nm)[1]
                self.assertTrue(any(sentinel in f and "can't be audited" in f for f in failures), failures)


class TestHookAudit(unittest.TestCase):
    """The test build's hooks never in a release image, always in the test
    build (docs/research/test-build.md, release separation)."""

    HOOKS = image_check.TEST_BUILD_REQUIRED + [
        "_ZN6tandem9cardputer9testhooks7Session9afterPassEm",
    ]
    TEST_IMAGE = b"\x000.1.0-test+gabc1234\x00[tandem] test %s\x00@tandem\x00"
    RELEASE_IMAGE = b"\x000.1.0+gabc1234\x00[tandem] status v=1 ev=%s\x00"

    def nm(self, names):
        return "\n".join(f"42000000 T {n}" for n in ["app_main", "__wrap_esp_flash_write"] + list(names))

    def audit(self, names, image, test_build, version):
        return image_check.audit_test_hooks(self.nm(names), image, test_build, version)[1]

    def test_clean_release_passes(self):
        self.assertEqual(self.audit([], self.RELEASE_IMAGE, False, "0.1.0"), [])
        self.assertEqual(self.audit([], self.RELEASE_IMAGE, False, "0.1.0-d2"), [])

    def test_each_hook_symbol_fails_a_release_image(self):
        for name in self.HOOKS:
            with self.subTest(name=name):
                failures = self.audit([name], self.RELEASE_IMAGE, False, "0.1.0")
                self.assertTrue(any("test hooks in a release image" in f for f in failures), failures)

    def test_undefined_hook_references_fail_a_release_image_too(self):
        nm = self.nm([]) + "\n         U __wrap__Z4loopv"
        failures = image_check.audit_test_hooks(nm, self.RELEASE_IMAGE, False, "0.1.0")[1]
        self.assertTrue(any("test hooks in a release image" in f for f in failures), failures)

    def test_every_symbol_shape_and_type_of_the_hooks_fails_a_release_image(self):
        # Clones, vtables, typeinfo, guards and local statics, and local
        # (lowercase) as well as global types: a search, over every type.
        for line in [
            "42000000 t _ZN6tandem9cardputer9testhooks7Session5startEm.constprop.0",
            "42000000 t _ZN6tandem9cardputer9testhooks11escapePieceEhbPc.isra.0",
            "42000000 t _ZN6tandem9cardputer9testhooks7Session4feedEh.lto_priv.0",
            "3c000000 r _ZTVN6tandem9cardputer9testhooks12_GLOBAL__N_112DeviceTargetE",
            "3c000000 V _ZTIN6tandem9cardputer9testhooks6TargetE",
            "3fc00000 b _ZGVZN6tandem9cardputer9testhooks11keyFromWordESt17basic_string_viewIcSt11char_traitsIcEERNS_8KeyEventEE6kNames",
            "3c000000 d _ZZN6tandem9cardputer9testhooks11escapePieceEhbPcE4kHex",
            "3fc00000 b _ZN6tandem9cardputer9testhooks12_GLOBAL__N_112gAdapterTextE",
            "3fc00000 B _ZN6tandem9cardputer9testhooks11serialInputE",
            "42000000 i _ZN6tandem9cardputer9testhooks1fEv",
            "42000000 u _ZN6tandem9cardputer9testhooks1gEv",
        ]:
            with self.subTest(line=line):
                nm = self.nm([]) + "\n" + line
                failures = image_check.audit_test_hooks(nm, self.RELEASE_IMAGE, False, "0.1.0")[1]
                self.assertTrue(any("test hooks in a release image" in f for f in failures), failures)

    def test_empty_or_stripped_nm_output_fails_every_build(self):
        for test_build, image, version in [(False, self.RELEASE_IMAGE, "0.1.0"), (True, self.TEST_IMAGE, "0.1.0-test")]:
            with self.subTest(test_build=test_build):
                failures = image_check.audit_test_hooks("", image, test_build, version)[1]
                self.assertTrue(any("can't be audited" in f for f in failures), failures)

    def test_test_version_components(self):
        for version in ["0.1.0-test", "0.1.0-test-d2", "0.1.0-d2-test", "0.1.0-test+gabc1234"]:
            with self.subTest(version=version):
                self.assertTrue(image_check.is_test_version(version))
                failures = self.audit([], self.RELEASE_IMAGE, False, version)
                self.assertTrue(any("has a '-test' component" in f for f in failures), failures)
                self.assertEqual(self.audit(self.HOOKS, self.TEST_IMAGE, True, version), [])
        for version in ["0.1.0", "0.1.0-d2", "0.1.0-tested", ""]:
            with self.subTest(version=version):
                self.assertFalse(image_check.is_test_version(version))

    def test_a_test_version_string_in_the_image_fails_a_release_image(self):
        # Found in the bytes, without the ELF or the declared version.
        for text in [b"0.1.0-test+gabc1234", b"0.1.0-test-d2+gabc1234.dirty", b"0.1.0-d2-test+gunknown"]:
            with self.subTest(text=text):
                image = self.RELEASE_IMAGE + b"\x00" + text + b"\x00"
                failures = image_check.audit_image_hooks(image, False)[1]
                self.assertTrue(any("test version string" in f for f in failures), failures)
        self.assertEqual(image_check.audit_image_hooks(self.RELEASE_IMAGE, False)[1], [])
        failures = image_check.audit_image_hooks(b"\x00[tandem] test \x00@tandem\x00", True)[1]
        self.assertTrue(any("no X.Y.Z-test+g<commit>" in f for f in failures), failures)

    def test_protocol_strings_fail_a_release_image_even_without_symbols(self):
        # Literal, not the gate's own list: dropping one from the gate fails here.
        for marker in [b"[tandem] test ", b"@tandem"]:
            with self.subTest(marker=marker):
                failures = self.audit([], b"\x00" + marker + b"\x00", False, "0.1.0")
                self.assertTrue(any("protocol strings in a release image" in f for f in failures), failures)

    def test_a_test_version_fails_a_release_image(self):
        failures = self.audit([], self.RELEASE_IMAGE, False, "0.1.0-test")
        self.assertTrue(any("release version" in f for f in failures), failures)
        failures = self.audit([], self.RELEASE_IMAGE, False, "0.1.0-test-d2")
        self.assertTrue(any("release version" in f for f in failures), failures)

    def test_required_seams_are_the_test_envs_wraps(self):
        # Every -Wl,--wrap of env:cardputer-test, and nothing else: a wrap
        # added there without a gate entry, or dropped from the gate, fails.
        import configparser

        ini = configparser.ConfigParser(interpolation=None)
        ini.read(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "platformio.ini"))
        flags = ini["env:cardputer-test"]["build_flags"].split()
        wraps = {"__wrap_" + f.split("=", 1)[1] for f in flags if f.startswith("-Wl,--wrap=")}
        self.assertEqual(len(wraps), 4)
        self.assertEqual(set(image_check.TEST_BUILD_REQUIRED), wraps)

    def test_complete_test_build_passes(self):
        self.assertEqual(self.audit(self.HOOKS, self.TEST_IMAGE, True, "0.1.0-test"), [])

    def test_each_missing_seam_fails_a_test_build(self):
        for name in image_check.TEST_BUILD_REQUIRED:
            with self.subTest(name=name):
                names = [n for n in self.HOOKS if n != name]
                failures = self.audit(names, self.TEST_IMAGE, True, "0.1.0-test")
                self.assertTrue(any("without its hooks" in f and name in f for f in failures), failures)

    def test_test_build_needs_its_strings_and_version(self):
        failures = self.audit(self.HOOKS, self.RELEASE_IMAGE, True, "0.1.0-test")
        self.assertTrue(any("protocol's strings" in f for f in failures), failures)
        failures = self.audit(self.HOOKS, self.TEST_IMAGE, True, "0.1.0")
        self.assertTrue(any("lacks a '-test' component" in f for f in failures), failures)

    def test_engine_test_seam_fails_every_build(self):
        seam = "_ZN6tandem6detail29setRoleSourceWrapperForTestsEPFSt10unique_ptrINS0_10RoleSourceESt14default_deleteIS2_EES5_E"
        for test_build, image, version, names in [
            (False, self.RELEASE_IMAGE, "0.1.0", []),
            (True, self.TEST_IMAGE, "0.1.0-test", self.HOOKS),
        ]:
            with self.subTest(test_build=test_build):
                failures = self.audit(names + [seam], image, test_build, version)
                self.assertTrue(any("engine's test seam" in f for f in failures), failures)
        # What a build with -D TANDEM_TEST_HOOKS=1 actually links: game.cpp
        # calls the getters; --gc-sections drops the setters.
        for leaked in ["_ZN6tandem6detail21compiledRolesForTestsEv", "_ZN6tandem6detail25roleSourceWrapperForTestsEv"]:
            with self.subTest(leaked=leaked):
                failures = self.audit([leaked], self.RELEASE_IMAGE, False, "0.1.0")
                self.assertTrue(any("engine's test seam" in f for f in failures), failures)


class MapHookAudit(unittest.TestCase):
    """The map, independent of nm: a stripped ELF hides symbols, not inputs."""

    RELEASE_MAP = MAP
    TEST_MAP = MAP + " .text  0x42004d7c  0x40 .pio/build/cardputer-test/src/test_hooks/test_main.cpp.o\n"

    def test_clean_release_map_passes(self):
        self.assertEqual(image_check.audit_map_hooks(self.RELEASE_MAP, False), [])

    def test_hook_objects_or_symbols_in_a_release_map_fail(self):
        for extra in [
            " .text  0x42004d7c  0x40 .pio/build/cardputer/src/test_hooks/test_protocol.cpp.o\n",
            " .flash.text  0x42004d7c  0x40 .pio/build/cardputer/src/test_hooks/test_main.cpp.o\n",
            "_ZN6tandem9cardputer9testhooks7Session5startEm  .pio/build/cardputer/src/x.cpp.o\n",
        ]:
            with self.subTest(extra=extra):
                failures = image_check.audit_map_hooks(self.RELEASE_MAP + extra, False)
                self.assertTrue(any("release map" in f for f in failures), failures)

    def test_test_build_map_must_link_its_glue(self):
        self.assertEqual(image_check.audit_map_hooks(self.TEST_MAP, True), [])
        failures = image_check.audit_map_hooks(self.RELEASE_MAP, True)
        self.assertTrue(any("test_main.cpp.o" in f for f in failures), failures)


class UploadAudit(unittest.TestCase):
    """`pio run -t upload` searches for a serial port by itself and writes to whatever device it
    finds. A test build uploads only through refuse_upload.py, which writes nothing and fails, so a
    copied or edited env that would upload the test image fails its own build (post_build.py)."""

    REFUSE = '"$PYTHONEXE" -I "$PROJECT_DIR/scripts/refuse_upload.py"'

    def test_a_test_build_uploads_only_through_the_refusal(self):
        self.assertEqual(image_check.audit_upload(True, "custom", self.REFUSE), [])
        self.assertEqual(image_check.audit_upload(True, " custom ", self.REFUSE), [])

    def test_a_test_build_with_any_other_upload_fails(self):
        for protocol, command in (
            ("", ""),
            ("esptool", ""),
            ("esptool", self.REFUSE),
            ("custom", ""),
            ("custom", '"$PYTHONEXE" -I "$PROJECT_DIR/scripts/upload.py"'),
            ("custom", '"$PYTHONEXE" -I "$PROJECT_DIR/scripts/not_refuse_upload.py"'),
            ("custom", '"$PYTHONEXE" -I "$PROJECT_DIR/scripts/refuse_upload.py.bak"'),
            ("CUSTOM", self.REFUSE),
        ):
            with self.subTest(protocol=protocol, command=command):
                failures = image_check.audit_upload(True, protocol, command)
                self.assertEqual(len(failures), 1, failures)
                self.assertIn("refuse_upload.py", failures[0])

    def test_a_release_build_uploads_as_configured(self):
        for protocol, command in (("", ""), ("esptool", ""), ("custom", self.REFUSE)):
            with self.subTest(protocol=protocol):
                self.assertEqual(image_check.audit_upload(False, protocol, command), [])


class CommandLine(unittest.TestCase):
    """The hand check: image-only checks always run, and the audits that need
    the map or nm output fail when it is missing rather than pass."""

    def run_main(self, image, *args):
        import contextlib
        import io
        import tempfile

        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "app.bin")
            with open(path, "wb") as f:
                f.write(image)
            argv = [path]
            for a in args:
                if isinstance(a, tuple):
                    flag, text = a
                    p = os.path.join(d, flag.strip("-"))
                    with open(p, "w") as f:
                        f.write(text)
                    argv += [flag, p]
                else:
                    argv.append(a)
            out = io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
                code = image_check.main(argv + ["--json"])
            return code, json.loads(out.getvalue())

    def image_with(self, text):
        image = bytearray(make_image())
        at = 300  # inside the segment, after the app descriptor
        image[at : at + len(text)] = text
        return reseal(bytes(image))

    def full_map(self):
        names = [
            "__wrap_" + g for g in image_check.GUARDED
        ] + list(image_check.MUST_COME_FROM_FLASH_GUARD)
        lines = "".join(f"{n:<50}.pio/build/cardputer/src/flash_guard.cpp.o\n" for n in names)
        return "Cross Reference Table\n\nSymbol                                            File\n" + lines

    def test_without_map_or_nm_output_it_fails(self):
        code, report = self.run_main(make_image())
        self.assertEqual(code, 1)
        self.assertTrue(any("no --map" in f for f in report["failures"]), report["failures"])
        self.assertTrue(any("no --nm-output" in f for f in report["failures"]), report["failures"])
        self.assertIs(report["test_build"], False)

    def test_image_only_checks_run_without_nm_output(self):
        image = self.image_with(b"0.1.0-test+gabc1234\x00[tandem] test \x00@tandem\x00")
        code, report = self.run_main(image)
        self.assertEqual(code, 1)
        self.assertTrue(any("test protocol strings in a release image" in f for f in report["failures"]))
        self.assertTrue(any("test version string" in f for f in report["failures"]))

    def test_a_clean_release_passes_with_both_inputs(self):
        code, report = self.run_main(make_image(), ("--map", self.full_map()), ("--nm-output", SENTINELS))
        self.assertEqual(report["failures"], [])
        self.assertEqual(code, 0)
        code, report = self.run_main(make_image(), ("--map", self.full_map()), ("--nm-output", ""))
        self.assertEqual(code, 1)

    def test_the_env_is_recorded_only_when_given(self):
        # post_build.py records the env; by hand, --env does (the write guard
        # needs it). Never guessed: without --env the report names none.
        inputs = (("--map", self.full_map()), ("--nm-output", SENTINELS))
        code, report = self.run_main(make_image(), *inputs, "--env", "cardputer-diag")
        self.assertEqual((code, report["env"]), (0, "cardputer-diag"))
        self.assertEqual(list(report)[:3], ["version", "test_build", "env"])
        code, report = self.run_main(make_image(), *inputs)
        self.assertEqual(code, 0)
        self.assertNotIn("env", report)


if __name__ == "__main__":
    unittest.main()

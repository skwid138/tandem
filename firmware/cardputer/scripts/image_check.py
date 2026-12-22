#!/usr/bin/env python3
"""Checks the Cardputer app image and audits the link map for flash writers.

Used by post_build.py after every build, and runnable by hand:

    python3 -I scripts/image_check.py .pio/build/cardputer/firmware.bin \
        --map .pio/build/cardputer/firmware.map --nm-output nm.txt \
        [--test-build] [--firmware-version X.Y.Z] [--budget 0x200000] \
        [--env cardputer] [--json]

where nm.txt is `xtensa-esp32s3-elf-nm firmware.elf` output. Without --map
or --nm-output the check fails: their audits are not optional. --env records
the PlatformIO env that built the image in the report, where post_build.py
records it: the write guard refuses a report that names none.

Exit 0 if every check passes, 1 if one fails, 2 on usage errors.

Image checks (ESP-IDF v5.5 app image format, esp_image_format.h and
esp_app_desc.h):
- app-only: magic 0xE9 at offset 0 and the first segment loads into DROM, so
  it is not a bootloader or a merged image (no partition table at 0x8000);
- chip ESP32-S3 (chip id 9), 8 MB flash size in the header;
- the checksum byte and the appended SHA-256 are right;
- nothing follows the hash (no secure-boot signature block);
- the app descriptor's magic is present;
- the image, rounded up to 64 KiB, fits the app slot budget.

Map audit (needs a map linked with -Wl,--cref): the guarded flash write and
erase functions must have no callers left (every call goes to the __wrap_
stubs), and the stubs must be linked. Other flash-writing or radio functions
that the inputs reference are listed for the record.

ELF audit (needs nm output for the final ELF): none of FORBIDDEN_LINKED may be
in the image (the real flash write/erase API, Wi-Fi, Bluetooth and Matter
start-up, flash filesystems, OTA writes). Watched functions that are linked are
listed for the record, not failed: being linked is not being called.

nm output that doesn't define SENTINEL_SYMBOLS (a stripped ELF, empty
output) fails: an audit of nothing would pass everything.

Test-build audit: a release image must hold none of the test build's hooks
(src/test_hooks/, env:cardputer-test). The image alone: neither protocol
string and no X.Y.Z-test+g<commit> version. The map: no input object from
test_hooks/ and no testhooks symbol. nm: no symbol of any type naming the
testhooks namespace or the hooks' wraps. A declared version may not have a
"-test" component. A test build (--test-build, from custom_test_hooks = yes)
must hold every wrap, both strings and the test version, and link its glue,
so the two can never pass for each other. No build may link the engine's own
test seam (TANDEM_TEST_HOOKS, engine/src/role_source.hpp).
"""

import argparse
import hashlib
import json
import re
import struct
import sys

ESP_IMAGE_MAGIC = 0xE9
APP_DESC_MAGIC = 0xABCD5432
CHIP_ID_ESP32S3 = 9
FLASH_SIZE_8MB = 3  # high nibble of header byte 3: 0=1MB, 1=2MB, 2=4MB, 3=8MB, 4=16MB
SLOT_ALIGN = 0x10000
MERGED_TEST_OFFSET = 0x8000
# ESP32-S3 DROM (flash-mapped data) window; an app's first segment is its
# rodata with the app descriptor, a bootloader's is RAM.
DROM_LOW, DROM_HIGH = 0x3C000000, 0x3E000000

GUARDED = [
    "esp_flash_write",
    "esp_flash_write_encrypted",
    "esp_flash_erase_region",
    "esp_flash_erase_chip",
    "esp_partition_write",
    "esp_partition_write_raw",
    "esp_partition_erase_range",
    "nvs_flash_init",
    # SD formatting: FatFs's f_mkfs, reached by SD.begin(..., format_if_empty).
    "f_mkfs",
]

# Only the flash libraries may touch the flash chip driver directly; anyone
# else could write the flash below the wrapped API (review 2, G1).
XREF_RESTRICTED = r"esp_flash_default_chip|esp_flash_chip_\w+|memspi_host_\w+|spi_flash_hal_(program|erase)\w*"
XREF_ALLOWED = r"(lib(spi_flash|hal|espcoredump|esp_partition|app_update)\.a\(.*\)|libFrameworkArduino\.a\(Esp\.cpp\.o\))"

# Defined by src/flash_guard.cpp, not by the framework's weak defaults.
MUST_COME_FROM_FLASH_GUARD = ["verifyRollbackLater"]

# Reported if present. Patterns match whole symbol names.
WATCHED = [
    r"esp_ota_\w+",
    r"nvs_flash_\w+",
    r"nvs_set_\w+",
    r"nvs_erase_\w+",
    r"nvs_commit",
    r"bootloader_flash_(write|erase_\w+)",
    r"esp_rom_spiflash_(write\w*|erase_\w+)",
    r"esp_flash_set_(chip_write_protect|protected_region)",
    r"esp_flash_write_protect_crypt_cnt",
    r"esp_core_dump_image_erase",
    r"esp_vfs_spiffs_register|esp_spiffs_format",
    r"esp_vfs_littlefs_register|esp_littlefs_format",
    r"esp_vfs_fat_spiflash_mount\w*|wl_mount",
    r"esp_wifi_init|esp_wifi_start",
    r"esp_bt_controller_init|esp_bt_controller_enable|esp_bluedroid_init|nimble_port_init",
    r"_ZN\w*UpdateClass\w*",
    r"_ZN\w*Preferences\w*",
    r"_ZN\w*LittleFSFS\w*|_ZN\w*SPIFFSFS\w*",
]

# Must not be in the final image at all.
FORBIDDEN_LINKED = [
    r"esp_flash_write",
    r"esp_flash_write_encrypted",
    r"esp_flash_erase_region",
    r"esp_flash_erase_chip",
    r"esp_partition_write",
    r"esp_partition_write_raw",
    r"esp_partition_erase_range",
    r"nvs_flash_init",
    r"nvs_flash_init_partition\w*",
    r"nvs_flash_secure_init\w*",
    r"nvs_flash_erase\w*",
    r"f_mkfs",
    # Flash writers below the esp_flash API: ROM routines and the status
    # register (review 2, G1). esp_rom_spiflash_write_enable stays allowed:
    # the octal-flash init references it.
    r"_?esp_rom_spiflash_(write(?!_enable)\w*|erase\w*|unlock|clear_bp)",
    r"SPIWrite|SPIErase\w*|SPIUnlock|SPI_Write_Encrypt\w*",
    r"esp_flash_set_protected_region|esp_flash_set_chip_write_protect|esp_flash_set_io_mode|esp_flash_init",
    r"esp_ota_(begin|write\w*|end|set_boot_partition|erase_last_boot_app_partition)",
    r"esp_core_dump_image_erase",
    r"esp_wifi_init|esp_wifi_start",
    r"esp_bt_controller_(init|enable)|esp_bluedroid_(init|enable)|nimble_port_init",
    r"esp_vfs_spiffs_register|esp_spiffs_format",
    r"esp_vfs_littlefs_register|esp_littlefs_format",
    r"esp_vfs_fat_spiflash_mount\w*|wl_mount",
    r"\w*UpdateClass\w*",
    r"\w*Preferences\w*",
    r"\w*EEPROMClass\w*",
    r"\w*esp_matter\w*",
    r"_ZN4chip\w*",
]


# Symbols every build of this firmware defines. nm output without them is not
# an audit (a stripped ELF prints nothing, and every symbol check would pass),
# so the ELF audits fail instead: app_main (the framework's entry) and
# flash_guard's wrap, which the map audit already requires.
SENTINEL_SYMBOLS = ["app_main", "__wrap_esp_flash_write"]
# The test build's hooks (docs/research/test-build.md). A symbol name that
# contains any of these, of any type, defined or not, means the hooks are in
# the image. A search, not a match: vtables (_ZTV), guards (_ZGV), local
# statics (_ZZ) and clones (.constprop.0, .isra.0, .lto_priv.0) all count.
TEST_HOOK_SYMBOLS = r"9testhooks|^__wrap__Z4loopv|^__wrap__ZN6tandem9cardputer"
# The protocol's own strings: caught even if the symbols were renamed.
TEST_HOOK_STRINGS = [b"[tandem] test ", b"@tandem"]
# Every seam the test build needs; one missing means a hook silently does
# nothing.
TEST_BUILD_REQUIRED = [
    "__wrap__Z4loopv",
    "__wrap__ZN6tandem9cardputer14drainKeyEventsERNS0_10Tca8418BusE",
    "__wrap__ZN6tandem9cardputer11showMessageEPKcSt16initializer_listIS2_E",
    "__wrap__ZN6tandem9cardputer12presentFrameERKNS_11FramebufferE",
]
# A "-test" component in custom_firmware_version (0.1.0-test, 0.1.0-test-d2,
# 0.1.0-d2-test), and the version string version.py puts in the image
# (X.Y.Z...-test...+g<commit>), found without the ELF.
TEST_VERSION = r"-test(?=$|[-+.])"
TEST_VERSION_IN_IMAGE = rb"\d+\.\d+\.\d+[-.0-9A-Za-z]*-test(?=[-+.])[-.0-9A-Za-z]*\+g(?:[0-9a-f]{7}|unknown)"
# The test build's sources, as the map names its input objects.
TEST_HOOK_OBJECTS = "/test_hooks/"
# The engine's seams for its own tests (TANDEM_TEST_HOOKS, engine/src/
# role_source.hpp), never in firmware: any tandem function named ...ForTests.
# A build with the macro links the getters game.cpp calls
# (_ZN6tandem6detail21compiledRolesForTestsEv, ...25roleSourceWrapperForTestsEv).
ENGINE_TEST_SEAM = r"_ZN6tandem\w*ForTests\w*"


def check_image(data, budget):
    """Returns (facts, failures) for an app image's bytes."""
    facts, failures = {}, []

    def fail(msg):
        failures.append(msg)

    if len(data) < 24 + 8:
        fail("image too short")
        return facts, failures
    magic, segments, spi_mode, spi_size_freq, entry = struct.unpack_from("<BBBBI", data, 0)
    chip_id, min_rev = struct.unpack_from("<HB", data, 12)
    hash_appended = data[23]
    facts.update(
        size=len(data),
        segments=segments,
        entry=hex(entry),
        chip_id=chip_id,
        flash_size_code=spi_size_freq >> 4,
        spi_mode=spi_mode,
        hash_appended=hash_appended,
    )
    if magic != ESP_IMAGE_MAGIC:
        fail(f"magic 0x{magic:02X}, expected 0xE9")
        return facts, failures
    if chip_id != CHIP_ID_ESP32S3:
        fail(f"chip id {chip_id}, expected {CHIP_ID_ESP32S3} (ESP32-S3)")
    if spi_size_freq >> 4 != FLASH_SIZE_8MB:
        fail(f"flash size code {spi_size_freq >> 4}, expected {FLASH_SIZE_8MB} (8 MB)")

    offset = 24
    checksum = 0xEF
    load_addrs = []
    for _ in range(segments):
        if offset + 8 > len(data):
            fail("segment header past the end")
            return facts, failures
        load, length = struct.unpack_from("<II", data, offset)
        offset += 8
        if offset + length > len(data):
            fail("segment data past the end")
            return facts, failures
        load_addrs.append(load)
        for b in data[offset : offset + length]:
            checksum ^= b
        if len(load_addrs) == 1:
            desc_magic = struct.unpack_from("<I", data, offset)[0]
            facts["app_desc_magic_ok"] = desc_magic == APP_DESC_MAGIC
            if desc_magic == APP_DESC_MAGIC:
                facts["app_version"] = data[offset + 16 : offset + 48].split(b"\0")[0].decode("ascii", "replace")
                facts["project_name"] = data[offset + 48 : offset + 80].split(b"\0")[0].decode("ascii", "replace")
                facts["idf_version"] = data[offset + 112 : offset + 144].split(b"\0")[0].decode("ascii", "replace")
        offset += length
    facts["first_segment_load"] = hex(load_addrs[0]) if load_addrs else None
    if not load_addrs or not DROM_LOW <= load_addrs[0] < DROM_HIGH:
        fail("first segment is not in DROM: not an app image (bootloader or merged image?)")
    if not facts.get("app_desc_magic_ok"):
        fail("app descriptor magic missing")

    # Padding up to a 16-byte boundary, minus the checksum byte.
    offset += 15 - (offset % 16)
    if offset >= len(data):
        fail("checksum byte missing")
        return facts, failures
    if data[offset] != checksum:
        fail(f"checksum 0x{data[offset]:02X}, computed 0x{checksum:02X}")
    offset += 1
    if hash_appended != 1:
        fail("no SHA-256 appended")
    else:
        digest = hashlib.sha256(data[:offset]).digest()
        if data[offset : offset + 32] != digest:
            fail("appended SHA-256 does not match")
        offset += 32
    if offset != len(data):
        fail(f"{len(data) - offset} bytes after the image (a signature block?)")

    # Launcher tells a merged image from an app by the partition-table magic
    # AA 50 at 0x8000 (review 2, G3): an app must not have it there, and must
    # be long enough for the test to mean anything.
    if len(data) <= MERGED_TEST_OFFSET + 0x10:
        fail(f"image too short ({len(data)} B) for Launcher's merged-image test at 0x8000")
    elif data[MERGED_TEST_OFFSET : MERGED_TEST_OFFSET + 2] == b"\xaa\x50":
        fail("bytes AA 50 at 0x8000: Launcher would take this app for a merged image")

    slot = (len(data) + SLOT_ALIGN - 1) // SLOT_ALIGN * SLOT_ALIGN
    facts.update(slot_bytes=slot, slot_budget=budget, slot_headroom=budget - slot)
    if slot > budget:
        fail(f"needs a {slot:#x}-byte slot, budget {budget:#x}")
    facts["sha256"] = hashlib.sha256(data).hexdigest()
    return facts, failures


def parse_cref(map_text):
    """{symbol: [defining file, referencing files...]} from ld's --cref table."""
    start = map_text.find("Cross Reference Table")
    if start < 0:
        return None
    table = {}
    current = None
    for line in map_text[start:].splitlines()[3:]:
        if not line.strip():
            continue
        if not line[0].isspace():
            parts = line.split(None, 1)
            current = parts[0]
            table[current] = [parts[1].strip()] if len(parts) > 1 else []
        elif current is not None:
            table[current].append(line.strip())
    return table


def _short(path):
    return re.sub(r"^.*/", "", path)


def audit_map(map_text):
    """Returns (report, failures) for a --cref map."""
    cref = parse_cref(map_text)
    if cref is None:
        return {}, ["no cross reference table in the map (link with -Wl,--cref)"]
    failures, guarded, watched = [], {}, {}
    for name in GUARDED:
        files = cref.get(name, [])
        callers = [_short(f) for f in files[1:]]
        guarded[name] = {"defined_in": _short(files[0]) if files else None, "callers": callers}
        if callers:
            failures.append(f"{name} still has callers: {', '.join(callers)}")
        wrap = cref.get("__wrap_" + name, [])
        if not wrap or "flash_guard" not in wrap[0]:
            failures.append(f"__wrap_{name} is not defined by flash_guard")
    restricted = re.compile("^(" + XREF_RESTRICTED + ")$")
    allowed = re.compile("^" + XREF_ALLOWED + "$")
    for name, files in sorted(cref.items()):
        if restricted.match(name):
            # Files after the first reference the symbol (ld --cref); a symbol
            # from the linker script has no defining file, so check them all.
            others = [_short(f) for f in files if not allowed.match(_short(f))]
            if others:
                failures.append(f"{name} is referenced outside the flash libraries: {', '.join(others)}")
    for name in MUST_COME_FROM_FLASH_GUARD:
        files = cref.get(name, [])
        if not files or "flash_guard" not in files[0]:
            failures.append(f"{name} is not defined by flash_guard")
    pattern = re.compile("^(" + "|".join(WATCHED) + ")$")
    for name, files in sorted(cref.items()):
        if pattern.match(name) and name not in GUARDED:
            watched[name] = {
                "defined_in": _short(files[0]) if files else None,
                "referenced_by": [_short(f) for f in files[1:]],
            }
    return {"guarded": guarded, "watched": watched}, failures


def audit_elf(nm_text):
    """Returns (report, failures) for `nm` output of the final ELF."""
    linked = {}
    for line in nm_text.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[1] in "TtWwDdBbRrAVv":
            linked[parts[2]] = parts[1]
    forbidden = re.compile("^(" + "|".join(FORBIDDEN_LINKED) + ")$")
    watched = re.compile("^(" + "|".join(WATCHED) + ")$")
    failures = missing_sentinels(nm_text)
    failures += [f"{name} is linked" for name in sorted(linked) if forbidden.match(name)]
    report = {
        "linked_watched": sorted(n for n in linked if watched.match(n) and not forbidden.match(n)),
        "wrap_stubs": sorted(n for n in linked if n.startswith("__wrap_")),
    }
    return report, failures


def _nm_entries(nm_text):
    """[(type, name, defined)] from nm output. Undefined entries (U, and weak
    ones not linked) are printed without an address."""
    entries = []
    for line in nm_text.splitlines():
        parts = line.split()
        if len(parts) >= 2 and len(parts[-2]) == 1:
            entries.append((parts[-2], parts[-1], len(parts) >= 3))
    return entries


def _defined(nm_text):
    return {name for _, name, defined in _nm_entries(nm_text) if defined}


def _some(names, limit=5):
    shown = ", ".join(names[:limit])
    return shown + (f" and {len(names) - limit} more" if len(names) > limit else "")


def missing_sentinels(nm_text):
    """The SENTINEL_SYMBOLS that nm output doesn't define, as failures."""
    defined = _defined(nm_text)
    missing = [n for n in SENTINEL_SYMBOLS if n not in defined]
    if not missing:
        return []
    return [f"nm output defines no {', '.join(missing)}: a stripped ELF or empty nm output can't be audited"]


# A test build's env uploads only through this refusal: PlatformIO's own
# upload searches for a serial port and writes to whatever device it finds.
REFUSE_UPLOAD = re.compile(r'(?:^|[\s"/])refuse_upload\.py(?=["\s]|$)')


def audit_upload(test_build, upload_protocol, upload_command):
    """Failures if a test build's env could be uploaded by PlatformIO: its
    upload_protocol must be custom and its upload_command must run
    scripts/refuse_upload.py. A release build uploads as configured."""
    if not test_build:
        return []
    if (upload_protocol or "").strip() == "custom" and REFUSE_UPLOAD.search(upload_command or ""):
        return []
    return [
        f"test build env uploads through upload_protocol {upload_protocol!r}, upload_command {upload_command!r}: "
        "it must be upload_protocol = custom with an upload_command that runs scripts/refuse_upload.py"
    ]


def is_test_version(version):
    return re.search(TEST_VERSION, version or "") is not None


def audit_image_hooks(image, test_build, version=None):
    """Returns (report, failures) from the image bytes alone, plus the
    declared custom_firmware_version when given."""
    strings = [s.decode("ascii") for s in TEST_HOOK_STRINGS if s in image]
    found = re.search(TEST_VERSION_IN_IMAGE, image)
    image_version = found.group(0).decode("ascii") if found else None
    failures = []
    if test_build:
        absent = [s.decode("ascii") for s in TEST_HOOK_STRINGS if s not in image]
        if absent:
            failures.append(f"test build without the protocol's strings: {', '.join(repr(a) for a in absent)}")
        if image_version is None:
            failures.append("test build image holds no X.Y.Z-test+g<commit> version string")
        if version is not None and not is_test_version(version):
            failures.append(f"test build version {version!r} lacks a '-test' component")
    else:
        if strings:
            failures.append(f"test protocol strings in a release image: {', '.join(repr(s) for s in strings)}")
        if image_version is not None:
            failures.append(f"release image holds a test version string: {image_version}")
        if version is not None and is_test_version(version):
            failures.append(f"release version {version!r} has a '-test' component")
    return {"hook_strings": strings, "image_test_version": image_version}, failures


def audit_map_hooks(map_text, test_build):
    """Returns failures from the link map (independent of nm): a release
    links no object from src/test_hooks/ and names no testhooks symbol; the
    test build links its glue."""
    if test_build:
        if TEST_HOOK_OBJECTS + "test_main.cpp.o" not in map_text:
            return ["test build map links no test_hooks/test_main.cpp.o"]
        return []
    failures = []
    objects = sorted({_short(m) for m in re.findall(r"\S*" + re.escape(TEST_HOOK_OBJECTS) + r"\S*", map_text)})
    if objects:
        failures.append(f"release map links test hook objects: {_some(objects)}")
    if "9testhooks" in map_text:
        failures.append("release map names testhooks symbols")
    return failures


def audit_test_hooks(nm_text, image, test_build, version):
    """Returns (report, failures): the test build's hooks against what the
    environment says it is (custom_test_hooks, custom_firmware_version)."""
    entries = _nm_entries(nm_text)
    defined = {name for _, name, d in entries if d}
    hook_pattern = re.compile(TEST_HOOK_SYMBOLS)
    hooks = sorted({name for _, name, _ in entries if hook_pattern.search(name)})
    seam_pattern = re.compile("^(" + ENGINE_TEST_SEAM + ")$")
    seam = sorted(n for n in defined if seam_pattern.match(n))
    failures = missing_sentinels(nm_text)
    if seam:
        failures.append(f"the engine's test seam is linked (TANDEM_TEST_HOOKS): {_some(seam)}")
    if test_build:
        missing = [n for n in TEST_BUILD_REQUIRED if n not in defined]
        if missing:
            failures.append(f"test build without its hooks: {_some(missing)} not linked")
    elif hooks:
        failures.append(f"test hooks in a release image: {_some(hooks)}")
    image_report, image_failures = audit_image_hooks(image, test_build, version)
    report = {
        "test_build": test_build,
        "version": version,
        "hook_symbols": len(hooks),
        "engine_test_seam": seam,
        **image_report,
    }
    return report, failures + image_failures


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("image")
    ap.add_argument("--map", help="the link map (-Wl,--cref); required")
    ap.add_argument("--nm-output", help="nm output for the final ELF; required")
    ap.add_argument("--budget", default="0x200000")
    ap.add_argument("--test-build", action="store_true", help="the image is env:cardputer-test's")
    ap.add_argument("--firmware-version", help="custom_firmware_version, checked against --test-build")
    ap.add_argument("--env", help="the PlatformIO env that built the image, recorded in the report (not checked)")
    ap.add_argument("--json", action="store_true", help="print the full report as JSON")
    args = ap.parse_args(argv)
    with open(args.image, "rb") as f:
        image = f.read()
    facts, failures = check_image(image, int(args.budget, 0))
    report = {"version": 1, "test_build": args.test_build}
    if args.env is not None:
        report["env"] = args.env  # where post_build.py puts it; the write guard checks it
    report["image"] = facts
    # The image-only checks always run; the others need their inputs, and a
    # missing input is a failure, never a silent pass.
    image_hooks, image_hook_failures = audit_image_hooks(image, args.test_build, args.firmware_version)
    report["test_hooks"] = {"test_build": args.test_build, **image_hooks}
    failures += image_hook_failures
    if args.map:
        with open(args.map, encoding="utf-8", errors="replace") as f:
            map_text = f.read()
        audit, audit_failures = audit_map(map_text)
        report["audit"] = audit
        failures += audit_failures + audit_map_hooks(map_text, args.test_build)
    else:
        failures.append("no --map: the map audits did not run")
    if args.nm_output:
        with open(args.nm_output, encoding="utf-8", errors="replace") as f:
            nm_text = f.read()
        elf, elf_failures = audit_elf(nm_text)
        report["elf"] = elf
        failures += elf_failures
        hooks, hook_failures = audit_test_hooks(nm_text, image, args.test_build, args.firmware_version)
        report["test_hooks"] = hooks
        # audit_test_hooks repeats the image-only checks and the sentinel
        # check; count each failure once.
        failures += [f for f in hook_failures if f not in failures]
    else:
        failures.append("no --nm-output: the ELF and test-hook symbol audits did not run")
    report["failures"] = failures
    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print(
            "image: {size} B, slot {slot_bytes:#x} of {slot_budget:#x}, sha256 {sha256}".format(**facts)
            if "sha256" in facts
            else "image: unreadable"
        )
        print("test_build: " + ("true" if args.test_build else "false"))
        for msg in failures:
            print("FAIL: " + msg, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

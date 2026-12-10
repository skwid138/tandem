# PlatformIO extra script: after firmware.bin is written, checks the image and
# audits the link map (scripts/image_check.py), writes the report next to the
# image, and fails the build if a check fails. A rejected image is renamed to
# firmware.bin.rejected so it cannot be mistaken for a good one.

import json
import os
import subprocess
import sys

Import("env")  # noqa: F821  (provided by SCons)

sys.path.insert(0, os.path.join(env.subst("$PROJECT_DIR"), "scripts"))  # noqa: F821
import image_check  # noqa: E402


def _check(target, source, env):
    image = target[0].get_abspath()
    build_dir = os.path.dirname(image)
    budget = int(env.GetProjectOption("custom_app_slot_budget"), 0)
    with open(image, "rb") as f:
        facts, failures = image_check.check_image(f.read(), budget)
    report = {"version": 1, "image": facts}
    map_path = os.path.join(build_dir, env.subst("${PROGNAME}.map"))
    if os.path.exists(map_path):
        with open(map_path, encoding="utf-8", errors="replace") as f:
            audit, audit_failures = image_check.audit_map(f.read())
        report["audit"] = audit
        failures += audit_failures
    else:
        failures.append(f"no map file at {map_path}")
    elf_path = os.path.join(build_dir, env.subst("${PROGNAME}.elf"))
    nm = env.subst("$CC").replace("-gcc", "-nm")
    try:
        nm_text = subprocess.run(
            [nm, elf_path], check=True, capture_output=True, text=True, env=env["ENV"]
        ).stdout
        elf, elf_failures = image_check.audit_elf(nm_text)
        report["elf"] = elf
        failures += elf_failures
    except (OSError, subprocess.CalledProcessError) as e:
        failures.append(f"nm failed on {elf_path}: {e}")
    report["failures"] = failures
    with open(os.path.join(build_dir, "image-check.json"), "w") as f:
        json.dump(report, f, indent=2)
    if "sha256" in facts:
        print(
            "Image check: {size} bytes, slot {slot_bytes:#x} of {slot_budget:#x} "
            "(headroom {slot_headroom}), sha256 {sha256}".format(**facts)
        )
    for msg in failures:
        print("Image check FAILED: " + msg)
    if failures:
        # Fail closed: a rejected image must not look like a usable one.
        os.replace(image, image + ".rejected")
        print(f"Image check: moved the image to {os.path.basename(image)}.rejected")
        return 1
    return 0


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", _check)  # noqa: F821

# PlatformIO extra script: after the app image (${PROGNAME}.bin) is written,
# checks the image and audits the link map and the ELF (scripts/image_check.py),
# including the test build's hooks against the environment's custom_test_hooks,
# writes the report next to the image (image-check.json, "test_build" at the
# top), and fails the build if a check fails or the check itself can't run. A
# rejected image is renamed to <name>.bin.rejected so it cannot be mistaken for
# a good one.

import json
import os
import subprocess
import sys

Import("env")  # noqa: F821  (provided by SCons)

sys.path.insert(0, os.path.join(env.subst("$PROJECT_DIR"), "scripts"))  # noqa: F821
import image_check  # noqa: E402


def _audit(image, build_dir, env, report):
    """Fills `report` and returns the failures. Anything that goes wrong in
    here is the caller's failure too."""
    budget = int(env.GetProjectOption("custom_app_slot_budget"), 0)
    # Only "yes" makes a test build; anything else is held to the release
    # rule (no hooks), so a typo fails closed.
    test_build = env.GetProjectOption("custom_test_hooks", "no").strip() == "yes"
    version = env.GetProjectOption("custom_firmware_version", "")
    report["test_build"] = test_build
    # A copied or edited test env that would let `pio run -t upload` write
    # its image fails here, at its first build.
    upload_failures = image_check.audit_upload(test_build, env.GetProjectOption("upload_protocol", ""),
                                               env.GetProjectOption("upload_command", ""))
    with open(image, "rb") as f:
        image_bytes = f.read()
    facts, failures = image_check.check_image(image_bytes, budget)
    report["image"] = facts
    # A test image never carries the release name, so no step that copies
    # firmware.bin can pick it up (docs/research/test-build.md).
    if test_build and os.path.basename(image) == "firmware.bin":
        failures.append("test build image named firmware.bin (PROGNAME must not be 'firmware')")
    map_path = os.path.join(build_dir, env.subst("${PROGNAME}.map"))
    if os.path.exists(map_path):
        with open(map_path, encoding="utf-8", errors="replace") as f:
            map_text = f.read()
        audit, audit_failures = image_check.audit_map(map_text)
        report["audit"] = audit
        failures += audit_failures + image_check.audit_map_hooks(map_text, test_build)
    else:
        failures.append(f"no map file at {map_path}")
    elf_path = os.path.join(build_dir, env.subst("${PROGNAME}.elf"))
    nm = env.subst("$CC").replace("-gcc", "-nm")
    try:
        nm_text = subprocess.run([nm, elf_path], check=True, capture_output=True, text=True, env=env["ENV"]).stdout
    except (OSError, subprocess.CalledProcessError) as e:
        failures.append(f"nm failed on {elf_path}: {e}")
        nm_text = ""  # the audits below then fail on the missing sentinels
    elf, elf_failures = image_check.audit_elf(nm_text)
    report["elf"] = elf
    failures += elf_failures
    hooks, hook_failures = image_check.audit_test_hooks(nm_text, image_bytes, test_build, version)
    report["test_hooks"] = hooks
    failures += [f for f in hook_failures if f not in failures]
    return failures + upload_failures


def _check(target, source, env):
    image = target[0].get_abspath()
    build_dir = os.path.dirname(image)
    json_path = os.path.join(build_dir, "image-check.json")
    # A report from an earlier build must never stand for this one.
    if os.path.exists(json_path):
        os.remove(json_path)
    # The env names which build this is (the game, diagnostics, the test build);
    # the write guard decides by it which devices may take the image (ENV_CLASSES).
    report = {"version": 1, "test_build": None, "env": env.subst("$PIOENV")}
    try:
        failures = _audit(image, build_dir, env, report)
    except Exception as e:  # noqa: BLE001  any error is a failed check, never a pass
        failures = [f"image check could not run: {type(e).__name__}: {e}"]
    report["failures"] = failures
    with open(json_path, "w") as f:
        json.dump(report, f, indent=2)
    facts = report.get("image", {})
    if "sha256" in facts:
        print(
            "Image check: {size} bytes, slot {slot_bytes:#x} of {slot_budget:#x} "
            "(headroom {slot_headroom}), sha256 {sha256}".format(**facts)
        )
    if report["test_build"]:
        # Release output stays as the hardware runbook expects it; only a
        # test build says so on the console ("test_build" is in the JSON either way).
        print("Image check: test_build: true (TEST BUILD: never for players' devices)")
    for msg in failures:
        print("Image check FAILED: " + msg)
    if failures:
        # Fail closed: a rejected image must not look like a usable one.
        os.replace(image, image + ".rejected")
        print(f"Image check: moved the image to {os.path.basename(image)}.rejected")
        return 1
    return 0


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", _check)  # noqa: F821

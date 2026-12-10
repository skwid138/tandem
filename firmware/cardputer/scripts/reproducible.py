# PlatformIO pre-build script: makes __DATE__ and __TIME__ deterministic.
# Arduino-ESP32's chip debug report embeds them (cores/esp32/chip-debug-report.cpp),
# which made two clean builds differ. GCC takes both from SOURCE_DATE_EPOCH when
# it is set; it is set here to the commit time of HEAD, so a given commit always
# builds the same bytes. An explicit SOURCE_DATE_EPOCH in the environment wins.

import os
import subprocess

Import("env")  # noqa: F821  (provided by SCons)

epoch = os.environ.get("SOURCE_DATE_EPOCH")
if not epoch:
    try:
        epoch = subprocess.run(
            ["git", "log", "-1", "--format=%ct"],
            cwd=env.subst("$PROJECT_DIR"),  # noqa: F821
            check=True,
            capture_output=True,
            text=True,
        ).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        epoch = "0"
env["ENV"]["SOURCE_DATE_EPOCH"] = epoch  # noqa: F821
print(f"SOURCE_DATE_EPOCH={epoch}")

# PlatformIO pre-build script: makes the build independent of when and where
# it runs, so two builds of one commit give the same bytes.
#
# - __DATE__ and __TIME__: Arduino-ESP32's chip debug report embeds them
#   (cores/esp32/chip-debug-report.cpp). GCC takes both from SOURCE_DATE_EPOCH,
#   set here to the commit time of HEAD. An explicit SOURCE_DATE_EPOCH wins.
# - Paths: __FILE__ in asserts (e.g. esp32-hal-uart.c) and the debug info
#   record source paths, and the ELF's SHA-256 is stored in the image. The
#   repository root and the PlatformIO core directory are mapped to fixed
#   names. GCC matches prefixes as text, so they are normalised first, and the
#   later (more specific) map is tried first.

import os
import subprocess

Import("env")  # noqa: F821  (provided by SCons)

project_dir = env.subst("$PROJECT_DIR")  # noqa: F821
repo_root = os.path.realpath(os.path.join(project_dir, "..", ".."))
core_dir = os.path.realpath(env.subst("$PROJECT_CORE_DIR"))  # noqa: F821

epoch = os.environ.get("SOURCE_DATE_EPOCH")
if not epoch:
    try:
        epoch = subprocess.run(
            ["git", "log", "-1", "--format=%ct"],
            cwd=project_dir,
            check=True,
            capture_output=True,
            text=True,
        ).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        epoch = "0"
env["ENV"]["SOURCE_DATE_EPOCH"] = epoch  # noqa: F821

env.Append(  # noqa: F821
    CCFLAGS=[
        f"-ffile-prefix-map={repo_root}=tandem",
        f"-ffile-prefix-map={core_dir}=pio-core",
    ]
)
print(f"SOURCE_DATE_EPOCH={epoch}; paths mapped: repository -> tandem, PlatformIO core -> pio-core")

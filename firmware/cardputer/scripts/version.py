# PlatformIO extra script: defines TANDEM_FIRMWARE_VERSION as "X.Y.Z+g<commit>"
# (".dirty" appended if the working tree has any change), from
# custom_firmware_version in platformio.ini and Git. The same commit always
# gives the same string, so it doesn't break reproducible builds. Applied to the
# project sources only (projenv), so a new commit doesn't rebuild the libraries.

import subprocess

Import("env", "projenv")  # noqa: F821  (provided by SCons)


def _git(*args):
    try:
        out = subprocess.run(
            ["git", *args],
            cwd=env.subst("$PROJECT_DIR"),  # noqa: F821
            check=True,
            capture_output=True,
            text=True,
        )
        return out.stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None


base = env.GetProjectOption("custom_firmware_version")  # noqa: F821
commit = _git("rev-parse", "--short=7", "HEAD")
if commit is None:
    version = f"{base}+gunknown"
else:
    # Untracked files count: a new source file changes the build too.
    dirty = _git("status", "--porcelain")
    version = f"{base}+g{commit}" + (".dirty" if dirty else "")

print(f"tandem firmware version: {version}")
projenv.Append(CPPDEFINES=[("TANDEM_FIRMWARE_VERSION", env.StringifyMacro(version))])  # noqa: F821

"""Build provenance guard: the firmware compiles this checkout's engine.

A PlatformIO pre-build script (platformio.ini, extra_scripts), so every build
runs it: the README's commands, CI, and a bare `pio run`.

Why: in review round 4 a firmware image was built from another worktree's
engine. A shared PLATFORMIO_LIBDEPS_DIR held tandem-engine.pio-link, which
records the directory it was installed from, so `symlink://../../engine`
resolved there. The image built, passed every gate and rebuilt identically,
with the wrong engine in it (closeout review N3).

Before anything compiles, the guard refuses:

- a libdeps, build or workspace directory outside this project. Those hold
  per-checkout state (installed libraries, links, objects), whether set by
  PLATFORMIO_LIBDEPS_DIR, PLATFORMIO_BUILD_DIR, PLATFORMIO_WORKSPACE_DIR or
  the same options in platformio.ini;
- a tandem-engine link that resolves anywhere but this checkout's engine/;
- a PlatformIO Core other than the version pinned in requirements-pio.txt.

Before linking, it refuses a firmware whose tandem-engine library was
compiled from anywhere else: that is what the Library Dependency Finder
actually built.

The PlatformIO core directory (PLATFORMIO_CORE_DIR: packages and platforms,
pinned and never modified by a build) may be shared between checkouts.

Tests: python3 -I firmware/cardputer/scripts/test_engine_guard.py
"""

import json
import os
import re

LIB_NAME = "tandem-engine"
LINK_NAME = LIB_NAME + ".pio-link"


def inside(path, root):
    """Whether `path` is `root` or lies under it, after resolving links."""
    p = os.path.realpath(path)
    r = os.path.realpath(root)
    return p == r or p.startswith(r.rstrip(os.sep) + os.sep)


def link_target(link_file):
    """The directory a .pio-link resolves to, as PlatformIO 6.2.0 resolves it
    (package/manager/_symlink.py, resolve_symlink): a relative path is joined
    to the directory recorded at install time, not to the project."""
    with open(link_file, encoding="utf-8") as f:
        data = json.load(f)
    uri = data["spec"]["uri"]
    if not uri.startswith("symlink://"):
        raise ValueError(f"{link_file}: not a symlink package: {uri}")
    target = uri[len("symlink://"):]
    if not os.path.isabs(target):
        target = os.path.normpath(os.path.join(data["cwd"], target))
    return os.path.realpath(target)


def pinned_core(requirements_file):
    """The PlatformIO Core version requirements-pio.txt pins, or None."""
    with open(requirements_file, encoding="utf-8") as f:
        m = re.search(r"^platformio==([0-9][0-9A-Za-z.+-]*)", f.read(), re.MULTILINE)
    return m.group(1) if m else None


def expected_engine(project_dir):
    return os.path.realpath(os.path.join(project_dir, "..", "..", "engine"))


def check_before_build(project_dir, dirs, env_name, core_version, requirements_file):
    """Problems found before compiling, as messages; [] when there are none.

    `dirs` maps a name ("libdeps", "build", "workspace") to the directory
    PlatformIO resolved for it."""
    problems = []
    for name, path in sorted(dirs.items()):
        if not inside(path, project_dir):
            problems.append(
                f"the {name} directory {path} is outside this project ({project_dir}). It holds this "
                f"checkout's own state; unset PLATFORMIO_{name.upper()}_DIR (and any {name}_dir option)."
            )
    pinned = pinned_core(requirements_file)
    if pinned is None:
        problems.append(f"{requirements_file} pins no platformio version")
    elif core_version != pinned:
        problems.append(
            f"PlatformIO Core {core_version} is running; this project pins {pinned} "
            f"(requirements-pio.txt). Use the README's .cache/pio-venv."
        )
    link = os.path.join(dirs.get("libdeps", ""), env_name, LINK_NAME)
    want = expected_engine(project_dir)
    if os.path.isfile(link):
        try:
            got = link_target(link)
        except (OSError, ValueError, KeyError) as e:
            problems.append(f"{link} can't be read: {e}")
        else:
            if got != want:
                problems.append(
                    f"{link} resolves to {got}, not this checkout's engine {want}. Delete it; "
                    f"the next build links the right one."
                )
    return problems


def check_compiled(project_dir, lib_paths):
    """Problems with what the Library Dependency Finder built: `lib_paths`
    maps each library builder's name to the directories it compiled from."""
    want = expected_engine(project_dir)
    found = lib_paths.get(LIB_NAME, [])
    if len(found) != 1:
        return [f"expected one {LIB_NAME} library in the build, found {len(found)}: {found}"]
    got = os.path.realpath(found[0])
    if got != want:
        return [f"{LIB_NAME} was compiled from {got}, not this checkout's engine {want}"]
    return []


def _scons(env):
    from platformio import __version__ as core_version

    project_dir = os.path.realpath(env.subst("$PROJECT_DIR"))
    dirs = {
        "libdeps": env.subst("$PROJECT_LIBDEPS_DIR"),
        "build": env.subst("$PROJECT_BUILD_DIR"),
        "workspace": env.subst("$PROJECT_WORKSPACE_DIR"),
    }
    requirements = os.path.join(project_dir, "requirements-pio.txt")
    problems = check_before_build(project_dir, dirs, env.subst("$PIOENV"), core_version, requirements)
    if problems:
        for p in problems:
            print(f"engine_guard: error: {p}")
        env.Exit(1)

    def verify(target, source, env):  # noqa: ARG001  (SCons action signature)
        paths = {}
        for lb in env.GetLibBuilders():
            paths.setdefault(lb.name, []).append(lb.path)
        found = check_compiled(project_dir, paths)
        for p in found:
            print(f"engine_guard: error: {p}")
        if found:
            return 1
        print(f"engine_guard: {LIB_NAME} compiled from {expected_engine(project_dir)}")
        return 0

    env.AddPreAction("$BUILD_DIR/${PROGNAME}.elf", verify)


try:
    Import("env")  # noqa: F821  (defined only when SCons runs this file)
except NameError:
    pass
else:
    _scons(env)  # noqa: F821

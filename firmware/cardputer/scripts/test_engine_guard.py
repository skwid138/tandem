#!/usr/bin/env python3
"""Tests for engine_guard.py, on temporary checkouts and links.

    python3 -I firmware/cardputer/scripts/test_engine_guard.py

The end-to-end negative test (a real build refused) runs in CI's firmware
job and in docs/development.md's isolation check; it needs PlatformIO.
"""

import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import engine_guard  # noqa: E402

PIN = "6.2.0"


def checkout(root, name):
    """A minimal checkout: <name>/engine and <name>/firmware/cardputer."""
    base = os.path.join(root, name)
    os.makedirs(os.path.join(base, "engine"))
    project = os.path.join(base, "firmware", "cardputer")
    os.makedirs(project)
    with open(os.path.join(project, "requirements-pio.txt"), "w", encoding="utf-8") as f:
        f.write(f"platformio=={PIN} \\\n    --hash=sha256:00\n")
    return project


def write_link(libdeps, env_name, cwd, uri="symlink://../../engine"):
    os.makedirs(os.path.join(libdeps, env_name), exist_ok=True)
    path = os.path.join(libdeps, env_name, engine_guard.LINK_NAME)
    spec = {"owner": None, "id": None, "name": "tandem-engine", "requirements": None, "uri": uri}
    with open(path, "w", encoding="utf-8") as f:
        json.dump({"cwd": cwd, "spec": spec}, f)
    return path


def own_dirs(project):
    ws = os.path.join(project, ".pio")
    return {"libdeps": os.path.join(ws, "libdeps"), "build": os.path.join(ws, "build"), "workspace": ws}


class GuardTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = os.path.realpath(self.tmp.name)
        self.mine = checkout(self.root, "mine")
        self.other = checkout(self.root, "other")

    def check(self, dirs=None, core=PIN):
        dirs = dirs or own_dirs(self.mine)
        req = os.path.join(self.mine, "requirements-pio.txt")
        return engine_guard.check_before_build(self.mine, dirs, "cardputer", core, req)

    def test_own_link_and_dirs_pass(self):
        write_link(own_dirs(self.mine)["libdeps"], "cardputer", self.mine)
        self.assertEqual(self.check(), [])

    def test_no_link_yet_passes(self):
        # The first build installs it; the pre-link check covers what compiled.
        self.assertEqual(self.check(), [])

    def test_link_installed_from_another_checkout_is_refused(self):
        # Review round 4's failure: the link records the other worktree's
        # project directory, so ../../engine resolves to its engine.
        write_link(own_dirs(self.mine)["libdeps"], "cardputer", self.other)
        problems = self.check()
        self.assertEqual(len(problems), 1)
        self.assertIn(os.path.join(self.root, "other", "engine"), problems[0])
        self.assertIn("not this checkout's engine", problems[0])

    def test_absolute_link_elsewhere_is_refused(self):
        uri = "symlink://" + os.path.join(self.root, "other", "engine")
        write_link(own_dirs(self.mine)["libdeps"], "cardputer", self.mine, uri)
        self.assertEqual(len(self.check()), 1)

    def test_link_through_a_symlinked_path_to_own_engine_passes(self):
        alias = os.path.join(self.root, "alias")
        os.symlink(os.path.join(self.root, "mine"), alias)
        write_link(own_dirs(self.mine)["libdeps"], "cardputer", os.path.join(alias, "firmware", "cardputer"))
        self.assertEqual(self.check(), [])

    def test_unreadable_link_is_refused(self):
        path = write_link(own_dirs(self.mine)["libdeps"], "cardputer", self.mine)
        with open(path, "w", encoding="utf-8") as f:
            f.write("{")
        self.assertEqual(len(self.check()), 1)

    def test_link_of_another_environment_is_not_read(self):
        write_link(own_dirs(self.mine)["libdeps"], "cardputer-diag", self.other)
        self.assertEqual(self.check(), [])

    def test_shared_libdeps_dir_is_refused(self):
        # PLATFORMIO_LIBDEPS_DIR pointed at another checkout's libdeps.
        dirs = own_dirs(self.mine)
        dirs["libdeps"] = own_dirs(self.other)["libdeps"]
        problems = self.check(dirs)
        self.assertEqual(len(problems), 1)
        self.assertIn("libdeps directory", problems[0])
        self.assertIn("PLATFORMIO_LIBDEPS_DIR", problems[0])

    def test_build_and_workspace_dirs_outside_are_refused(self):
        dirs = own_dirs(self.mine)
        dirs["build"] = os.path.join(self.root, "shared-build")
        dirs["workspace"] = os.path.join(self.root, "shared-ws")
        problems = self.check(dirs)
        self.assertEqual(len(problems), 2)
        self.assertTrue(any("PLATFORMIO_BUILD_DIR" in p for p in problems))
        self.assertTrue(any("PLATFORMIO_WORKSPACE_DIR" in p for p in problems))

    def test_a_sibling_whose_name_extends_the_project_is_outside(self):
        dirs = own_dirs(self.mine)
        dirs["libdeps"] = self.mine + "-libdeps"
        self.assertEqual(len(self.check(dirs)), 1)

    def test_core_version_must_match_the_pin(self):
        problems = self.check(core="6.1.18")
        self.assertEqual(len(problems), 1)
        self.assertIn("pins 6.2.0", problems[0])

    def test_requirements_without_a_pin_is_refused(self):
        with open(os.path.join(self.mine, "requirements-pio.txt"), "w", encoding="utf-8") as f:
            f.write("scons==4.8.1\n")
        self.assertEqual(len(self.check()), 1)

    def test_compiled_from_own_engine_passes(self):
        paths = {"tandem-engine": [os.path.join(self.root, "mine", "engine")], "M5GFX": ["/x"]}
        self.assertEqual(engine_guard.check_compiled(self.mine, paths), [])

    def test_compiled_from_another_engine_is_refused(self):
        paths = {"tandem-engine": [os.path.join(self.root, "other", "engine")]}
        problems = engine_guard.check_compiled(self.mine, paths)
        self.assertEqual(len(problems), 1)
        self.assertIn("was compiled from", problems[0])

    def test_missing_or_duplicated_engine_library_is_refused(self):
        self.assertEqual(len(engine_guard.check_compiled(self.mine, {})), 1)
        two = {"tandem-engine": [os.path.join(self.root, "mine", "engine")] * 2}
        self.assertEqual(len(engine_guard.check_compiled(self.mine, two)), 1)


if __name__ == "__main__":
    unittest.main()

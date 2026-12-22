#!/usr/bin/env python3
"""Tests for platformio.ini's extra scripts: CI's firmware script job runs every
scripts/test_*.py as a unittest file, so a PlatformIO extra script named like
one fails there (it needs SCons's `Import` and ends without a "Ran" line).

    python3 -I firmware/cardputer/scripts/test_extra_scripts.py
"""

import configparser
import fnmatch
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import image_check  # noqa: E402

PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read_ini(ini_path):
    parser = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(";",), strict=False)
    with open(ini_path, encoding="utf-8") as f:
        parser.read_file(f)
    return parser


def env_option(parser, section, name):
    """An env's option as PlatformIO resolves it: its own, then the envs it extends, then [env]."""
    seen = []
    while section and section not in seen:
        seen.append(section)
        if parser.has_option(section, name):
            return parser.get(section, name).strip()
        parent = parser.get(section, "extends", fallback="").split(",")[0].strip()
        section = parent if parent.startswith("env:") else ("env:" + parent if parent else None)
    return parser.get("env", name, fallback="").strip() if parser.has_section("env") else ""


def extra_scripts(ini_path):
    """{section: [script path relative to the project]} for every env's own extra_scripts
    (pre:/post: prefixes dropped; ${...} references to other sections skipped)."""
    parser = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(";",), strict=False)
    with open(ini_path, encoding="utf-8") as f:
        parser.read_file(f)
    found = {}
    for section in parser.sections():
        if not parser.has_option(section, "extra_scripts"):
            continue
        value = parser.get(section, "extra_scripts")
        paths = []
        for item in value.split():
            if item.startswith("${"):
                continue
            paths.append(item.split(":", 1)[1] if item.startswith(("pre:", "post:")) else item)
        found[section] = paths
    return found


class ExtraScripts(unittest.TestCase):
    def setUp(self):
        self.scripts = extra_scripts(os.path.join(PROJECT, "platformio.ini"))

    def test_the_ini_lists_extra_scripts(self):
        self.assertIn("env", self.scripts)
        self.assertIn("env:cardputer-test", self.scripts)

    def test_every_extra_script_exists(self):
        for section, paths in self.scripts.items():
            for path in paths:
                with self.subTest(section=section, script=path):
                    self.assertTrue(os.path.isfile(os.path.join(PROJECT, path)), f"{section}: {path} is missing")

    def test_no_extra_script_is_named_like_a_test(self):
        # CI's loop is scripts/test_*.py; unittest discovery's default pattern is test*.py.
        for section, paths in self.scripts.items():
            for path in paths:
                name = os.path.basename(path)
                with self.subTest(section=section, script=path):
                    self.assertFalse(fnmatch.fnmatch(name, "test*.py"),
                                     f"{section}: extra script {path} would run as a test in CI")


class TestBuildDebugLoad(unittest.TestCase):
    """`pio debug` writes the image through the debug server (OpenOCD's program_esp), not through
    upload, so refuse_upload.py never runs. platform-espressif32 8.0.0 generates program_esp only
    when debug_load_cmds is ["load"], the default, and "preload" uploads before the session; the
    test env's must load nothing."""

    def test_a_debug_session_loads_nothing_from_the_test_env(self):
        parser = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(";",), strict=False)
        with open(os.path.join(PROJECT, "platformio.ini"), encoding="utf-8") as f:
            parser.read_file(f)
        value = parser.get("env:cardputer-test", "debug_load_cmds", fallback="")
        cmds = [line.strip() for line in value.splitlines() if line.strip()]
        self.assertTrue(cmds, "env:cardputer-test sets no debug_load_cmds: pio debug would write the test image")
        for cmd in cmds:
            with self.subTest(cmd=cmd):
                self.assertTrue(cmd.startswith("echo "), f"{cmd!r} is not a gdb echo: it may load the test image")


class TestBuildUpload(unittest.TestCase):
    """`pio run -t upload` picks a serial port by itself and writes to whatever device it finds
    (platform-espressif32's AutodetectUploadPort). Every env that builds the test hooks uploads only
    through refuse_upload.py, which writes nothing and fails."""

    def test_every_env_with_the_hooks_uploads_only_through_the_refusal(self):
        parser = read_ini(os.path.join(PROJECT, "platformio.ini"))
        hooked = [s for s in parser.sections()
                  if s.startswith("env:") and env_option(parser, s, "custom_test_hooks") == "yes"]
        self.assertIn("env:cardputer-test", hooked)
        for section in hooked:
            with self.subTest(env=section):
                self.assertEqual(image_check.audit_upload(True, env_option(parser, section, "upload_protocol"),
                                                          env_option(parser, section, "upload_command")), [])

    def test_the_refusal_writes_nothing_and_fails(self):
        script = os.path.join(PROJECT, "scripts", "refuse_upload.py")
        with tempfile.TemporaryDirectory() as cwd:
            done = subprocess.run([sys.executable, "-I", "-B", script, "--port", "/dev/null", "firmware.bin"],
                                  capture_output=True, text=True, cwd=cwd, timeout=20)
            self.assertEqual(done.returncode, 1, done.stderr)
            self.assertIn("Nothing was written", done.stderr)
            self.assertEqual(done.stdout, "")
            self.assertEqual(os.listdir(cwd), [])


if __name__ == "__main__":
    unittest.main()

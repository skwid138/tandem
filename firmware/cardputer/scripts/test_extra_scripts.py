#!/usr/bin/env python3
"""Tests for platformio.ini's extra scripts: CI's firmware script job runs every
scripts/test_*.py as a unittest file, so a PlatformIO extra script named like
one fails there (it needs SCons's `Import` and ends without a "Ran" line).
post_build.py's gate and version.py's label run here as PlatformIO runs them,
with a fake SCons env, on synthetic builds and scratch Git repositories.

    python3 -I firmware/cardputer/scripts/test_extra_scripts.py
"""

import configparser
import contextlib
import fnmatch
import io
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import image_check  # noqa: E402
import test_image_check as images  # noqa: E402  (its synthetic image builders)

PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REFUSE = '"$PYTHONEXE" -I "$PROJECT_DIR/scripts/refuse_upload.py"'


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


class FakeSConsEnv:
    """The parts of PlatformIO's SCons env that post_build.py and version.py use."""

    MISSING = object()

    def __init__(self, project, options, build_dir="", pioenv="", progname="", cc=""):
        self.project, self.options = project, options
        self.build_dir, self.pioenv, self.progname, self.cc = build_dir, pioenv, progname, cc
        self.post_actions, self.defines = [], []

    def subst(self, text):
        for name, value in (("${PROGNAME}", self.progname), ("$PROJECT_DIR", self.project),
                            ("$BUILD_DIR", self.build_dir), ("$PIOENV", self.pioenv), ("$CC", self.cc)):
            text = text.replace(name, value)
        return text

    def GetProjectOption(self, name, default=MISSING):
        if name in self.options:
            return self.options[name]
        if default is self.MISSING:
            raise KeyError(name)  # an option the env doesn't set, with no default: PlatformIO raises too
        return default

    def __getitem__(self, key):
        if key != "ENV":
            raise KeyError(key)
        return dict(os.environ)

    def AddPostAction(self, target, action):
        self.post_actions.append((target, action))

    def StringifyMacro(self, value):
        return value

    def Append(self, **kwargs):
        self.defines += kwargs.get("CPPDEFINES", [])


def run_extra_script(name, env):
    """Runs scripts/<name> as PlatformIO does: SCons's `Import` provides env and projenv."""
    path = os.path.join(PROJECT, "scripts", name)
    with open(path, encoding="utf-8") as f:
        code = compile(f.read(), path, "exec")
    scope = {"Import": lambda *names: None, "env": env, "projenv": env, "__name__": name[:-3]}
    with contextlib.redirect_stdout(io.StringIO()) as out:
        exec(code, scope)  # noqa: S102  (the repository's own extra script)
    return out.getvalue()


class Node:
    def __init__(self, path):
        self.path = path

    def get_abspath(self):
        return self.path


def app_image(*strings):
    """A synthetic app image that the image checks pass, holding the strings (C strings)."""
    image = bytearray(images.make_image())
    blob = b"".join(s + b"\0" for s in strings)
    image[0x400 : 0x400 + len(blob)] = blob
    return images.reseal(bytes(image))


RELEASE_IMAGE = app_image(b"0.1.0+gabc1234")
TEST_IMAGE = app_image(b"0.1.0-test+gabc1234", b"[tandem] test ", b"@tandem")
RELEASE_MAP = images.CommandLine.full_map(None)
TEST_MAP = " .text  0x42004d7c  0x40 .pio/build/cardputer-test/src/test_hooks/test_main.cpp.o\n" + RELEASE_MAP
TEST_NM = images.SENTINELS + "".join(f"42000000 T {name}\n" for name in image_check.TEST_BUILD_REQUIRED)
TEST_ENV = {"custom_test_hooks": "yes", "custom_firmware_version": "0.1.0-test",
            "upload_protocol": "custom", "upload_command": REFUSE}
RELEASE_ENV = {"custom_firmware_version": "0.1.0"}


class PostBuildGate(unittest.TestCase):
    """post_build.py, the check every image passes after it is linked, run as PlatformIO runs it
    with a fake SCons env on synthetic images, maps and nm output: a test env that could upload its
    image, a test image under the release name, a custom_test_hooks other than "yes" and a check
    that can't run each fail the build, and the image becomes <name>.bin.rejected."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = tmp.name

    def build(self, pioenv, progname, image, map_text, nm_text, options):
        """(exit code, image-check.json, the build folder's files) for one image through the gate."""
        build_dir = os.path.join(self.dir, pioenv)
        os.makedirs(build_dir)
        for suffix, content in ((".bin", image), (".map", map_text), (".elf", nm_text)):
            with open(os.path.join(build_dir, progname + suffix), "wb") as f:
                f.write(content if isinstance(content, bytes) else content.encode())
        # post_build.py runs $CC with -gcc replaced by -nm on the ELF: this one prints the nm text.
        nm = os.path.join(self.dir, "fake-nm")
        with open(nm, "w") as f:
            f.write('#!/bin/sh\nexec cat "$1"\n')
        os.chmod(nm, stat.S_IRWXU)
        env = FakeSConsEnv(PROJECT, {"custom_app_slot_budget": "0x200000", **options}, build_dir=build_dir,
                           pioenv=pioenv, progname=progname, cc=os.path.join(self.dir, "fake-gcc"))
        run_extra_script("post_build.py", env)
        self.assertEqual(len(env.post_actions), 1)
        target, action = env.post_actions[0]
        image_path = os.path.join(build_dir, progname + ".bin")
        self.assertEqual(env.subst(target), image_path)
        with contextlib.redirect_stdout(io.StringIO()):
            code = action([Node(image_path)], [], env)
        with open(os.path.join(build_dir, "image-check.json"), encoding="utf-8") as f:
            report = json.load(f)
        return code, report, sorted(os.listdir(build_dir))

    def assertRejected(self, needle, code, report, files, name):
        self.assertEqual(code, 1, report["failures"])
        self.assertTrue(any(needle in f for f in report["failures"]), (needle, report["failures"]))
        self.assertIn(name + ".rejected", files)
        self.assertNotIn(name, files)

    def test_a_release_build_passes(self):
        code, report, files = self.build("cardputer", "firmware", RELEASE_IMAGE, RELEASE_MAP, images.SENTINELS,
                                         RELEASE_ENV)
        self.assertEqual((code, report["failures"]), (0, []))
        self.assertEqual((report["test_build"], report["env"]), (False, "cardputer"))
        self.assertIn("firmware.bin", files)

    def test_the_test_build_passes(self):
        code, report, files = self.build("cardputer-test", "tandem-test", TEST_IMAGE, TEST_MAP, TEST_NM, TEST_ENV)
        self.assertEqual((code, report["failures"]), (0, []))
        self.assertEqual((report["test_build"], report["env"]), (True, "cardputer-test"))
        self.assertIn("tandem-test.bin", files)

    def test_a_test_env_that_could_upload_fails_its_build(self):
        for n, (name, upload) in enumerate((
            ("esptool, the refusal's command left in", {"upload_protocol": "esptool"}),
            ("no upload_command", {"upload_command": None}),
            ("neither", {"upload_protocol": None, "upload_command": None}),
        )):
            with self.subTest(case=name):
                options = {k: v for k, v in {**TEST_ENV, **upload}.items() if v is not None}
                code, report, files = self.build(f"cardputer-test-{n}", "tandem-test", TEST_IMAGE, TEST_MAP,
                                                 TEST_NM, options)
                self.assertRejected("test build env uploads through", code, report, files, "tandem-test.bin")
                self.assertIs(report["test_build"], True)

    def test_a_test_image_under_the_release_name_fails(self):
        code, report, files = self.build("cardputer-test", "firmware", TEST_IMAGE, TEST_MAP, TEST_NM, TEST_ENV)
        self.assertRejected("test build image named firmware.bin", code, report, files, "firmware.bin")

    def test_only_yes_makes_a_test_build(self):
        # Anything else is held to the release rule, so a typo fails closed.
        for n, value in enumerate(("Yes", "YES", "true", "1", "on", "y")):
            with self.subTest(custom_test_hooks=value):
                code, report, files = self.build(f"cardputer-test-{n}", "tandem-test", TEST_IMAGE, TEST_MAP,
                                                 TEST_NM, {**TEST_ENV, "custom_test_hooks": value})
                self.assertRejected("test hooks in a release image", code, report, files, "tandem-test.bin")
                self.assertIs(report["test_build"], False)

    def test_a_check_that_can_not_run_fails_the_build(self):
        options = {"custom_app_slot_budget": "two megabytes", **RELEASE_ENV}
        code, report, files = self.build("cardputer", "firmware", RELEASE_IMAGE, RELEASE_MAP, images.SENTINELS,
                                         options)
        self.assertRejected("image check could not run", code, report, files, "firmware.bin")


class VersionLabel(unittest.TestCase):
    """version.py's label, which the release-write guard reads from the image: X.Y.Z+g<commit> only
    for a tree Git shows to be clean; .dirty for any change, an untracked file included, and when
    Git can't tell; +gunknown without a commit."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.repo = os.path.join(tmp.name, "repo")
        self.project = os.path.join(self.repo, "fw")
        os.makedirs(os.path.join(self.project, "src"))
        with open(os.path.join(self.project, "src", "a.cpp"), "w") as f:
            f.write("int a;\n")
        # No `git commit`: plumbing runs no hooks and needs no identity configured.
        self.git("init", "-q")
        self.git("add", "-A")
        tree = self.git("write-tree")
        commit = self.git("commit-tree", "--no-gpg-sign", "-m", "scratch", tree)
        self.git("update-ref", "HEAD", commit)
        self.clean = "0.1.0+g" + self.git("rev-parse", "--short=7", "HEAD")

    def git_env(self, **extra):
        env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        identity = {f"GIT_{who}_{what}": value for who in ("AUTHOR", "COMMITTER")
                    for what, value in (("NAME", "scratch"), ("EMAIL", "scratch@example.invalid"))}
        return {**env, **identity, **extra}

    def git(self, *args):
        return subprocess.run(["git", *args], cwd=self.repo, check=True, capture_output=True, text=True,
                              env=self.git_env(), timeout=20).stdout.strip()

    def label(self, project=None, **extra):
        env = FakeSConsEnv(project or self.project, {"custom_firmware_version": "0.1.0"})
        with mock.patch.dict(os.environ, self.git_env(**extra), clear=True):
            run_extra_script("version.py", env)
        self.assertEqual(len(env.defines), 1)
        name, value = env.defines[0]
        self.assertEqual(name, "TANDEM_FIRMWARE_VERSION")
        return value

    def untracked(self):
        with open(os.path.join(self.project, "src", "new.cpp"), "w") as f:
            f.write("int b;\n")

    def test_a_clean_tree_names_its_commit(self):
        self.assertRegex(self.clean, r"^0\.1\.0\+g[0-9a-f]{7}$")
        self.assertEqual(self.label(), self.clean)

    def test_an_untracked_file_is_a_change(self):
        self.untracked()
        self.assertEqual(self.label(), self.clean + ".dirty")

    def test_an_untracked_file_is_a_change_whatever_git_is_set_to_show(self):
        self.untracked()
        self.git("config", "status.showUntrackedFiles", "no")
        self.assertEqual(self.git("status", "--porcelain"), "")  # the setting hides it from a plain status
        self.assertEqual(self.label(), self.clean + ".dirty")

    def test_a_status_that_fails_is_not_clean(self):
        with open(os.path.join(self.repo, ".git", "index"), "wb") as f:
            f.write(b"not an index")
        done = subprocess.run(["git", "status", "--porcelain"], cwd=self.project, capture_output=True,
                              env=self.git_env(), timeout=20)
        self.assertNotEqual(done.returncode, 0)  # what the label must not read as clean
        self.assertEqual(self.label(), self.clean + ".dirty")

    def test_no_repository_names_no_commit(self):
        self.assertEqual(self.label(GIT_DIR=os.path.join(self.repo, "nonexistent")), "0.1.0+gunknown")


if __name__ == "__main__":
    unittest.main()

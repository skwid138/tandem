#!/usr/bin/env python3
"""Tests for firmware_gate.py: the classification, on real temporary Git
repositories, and the aggregate check's truth table.

    python3 -I .github/scripts/test_firmware_gate.py
"""

import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import firmware_gate as g  # noqa: E402

SCRIPT = os.path.join(HERE, "firmware_gate.py")


class DecideTest(unittest.TestCase):
    def test_documentation_and_content_only_skip(self):
        for paths in (["docs/a.md"], ["README.md", "firmware/cardputer/README.md"], ["content/example/x.toml"],
                      ["LICENSE", "docs/reviews/r.md", "content/lighthouse/adventure.toml"]):
            self.assertEqual(g.decide(paths)[0], "skip", paths)

    def test_anything_that_may_reach_the_firmware_builds(self):
        for path in ("engine/src/game.cpp", "engine/include/tandem/game.hpp", "engine/library.json",
                     "engine/tests/test_save.cpp", "firmware/cardputer/platformio.ini",
                     "firmware/cardputer/src/main.cpp", "firmware/cardputer/scripts/post_build.py",
                     "firmware/cardputer/requirements-pio.txt", "third_party/tomlplusplus/toml.hpp",
                     ".github/workflows/firmware.yml", ".github/scripts/firmware_gate.py",
                     ".github/workflows/ci.yml", "CMakeLists.txt", ".gitignore", "tools/x.py", "docs"):
            decision, reason = g.decide(["docs/a.md", path])
            self.assertEqual(decision, "build", path)
            self.assertIn(path, reason)

    def test_no_paths_builds(self):
        self.assertEqual(g.decide([])[0], "build")

    def test_the_native_harness_alone_doesnt_build_the_firmware(self):
        # The PlatformIO build reads firmware/cardputer, engine/ and third_party/, never
        # the native harness beside it.
        for paths in (["firmware/native-experiment/board/tca8418_model.cpp"],
                      ["firmware/native-experiment/CMakeLists.txt", "docs/research/native-firmware.md"]):
            self.assertEqual(g.decide(paths)[0], "skip", paths)


class DecideNativeTest(unittest.TestCase):
    """The native job's own decision: it runs whenever the build does, and for what only it reads."""

    def test_it_runs_whenever_the_firmware_builds(self):
        for paths in (["firmware/cardputer/src/main.cpp"], ["engine/src/game.cpp"], ["platform/headless/main.cpp"],
                      [".github/workflows/firmware.yml"], [".github/scripts/junit_gate.py"], []):
            self.assertEqual(g.decide(paths)[0], "build", paths)
            self.assertEqual(g.decide_native(paths, "build")[0], "run", paths)

    def test_adventure_content_runs_it_without_a_firmware_build(self):
        # The scenarios and stage C play content/example and content/lighthouse.
        for paths in (["content/example/scenes.toml"], ["content/lighthouse/adventure.toml", "docs/a.md"],
                      ["content/new-adventure/roles/a.toml"]):
            self.assertEqual(g.decide(paths)[0], "skip", paths)
            decision, reason = g.decide_native(paths, "skip")
            self.assertEqual(decision, "run", paths)
            self.assertIn(paths[0], reason)

    def test_the_native_harness_runs_it_without_a_firmware_build(self):
        for paths in (["firmware/native-experiment/board/tca8418_model.cpp"],
                      ["firmware/native-experiment/scenarios/archivist.keys"],
                      ["firmware/native-experiment/README.md"]):
            self.assertEqual(g.decide(paths)[0], "skip", paths)
            self.assertEqual(g.decide_native(paths, "skip")[0], "run", paths)

    def test_every_path_it_reads_runs_it_whatever_the_build_decides(self):
        # The native decision mustn't depend on SKIP_ONLY: a change that stops the
        # firmware build reading one of these paths must still run the native tests.
        for path in ("engine/src/game.cpp", "engine/include/tandem/game.hpp", "engine/CMakeLists.txt",
                     "platform/host/package_writer.cpp", "platform/host/CMakeLists.txt",
                     "platform/headless/main.cpp", "platform/headless/CMakeLists.txt",
                     "third_party/tomlplusplus/toml.hpp", "firmware/cardputer/src/main.cpp",
                     "firmware/cardputer/src/test_hooks/test_main.cpp", "firmware/cardputer/platformio.ini",
                     "firmware/cardputer/scripts/status_summary.py", "firmware/cardputer/requirements-pio.txt",
                     ".github/workflows/firmware.yml", ".github/scripts/junit_gate.py",
                     "content/example/scenes.toml", "firmware/native-experiment/CMakeLists.txt"):
            decision, reason = g.decide_native(["docs/a.md", path], "skip")
            self.assertEqual(decision, "run", path)
            self.assertIn(path, reason)

    def test_what_it_never_reads_doesnt_run_it_on_its_own(self):
        for path in ("platform/desktop/main.cpp", "tools/x.py", ".github/workflows/ci.yml",
                     ".github/scripts/firmware_gate.py", "CMakeLists.txt", "engine/README.md",
                     "platform/headless/README.md", "docs/research/native-firmware.md"):
            self.assertEqual(g.decide_native([path], "skip")[0], "skip", path)

    def test_documentation_alone_runs_neither(self):
        for paths in (["docs/research/native-firmware.md"], ["README.md", "LICENSE"],
                      ["firmware/cardputer/README.md"]):
            self.assertEqual(g.decide(paths)[0], "skip", paths)
            self.assertEqual(g.decide_native(paths, "skip")[0], "skip", paths)


class VerdictTest(unittest.TestCase):
    def test_truth_table(self):
        cases = [
            # (changes, decision, build, ok)
            ("success", "build", "success", True),
            ("success", "build", "failure", False),
            ("success", "build", "cancelled", False),
            ("success", "build", "skipped", False),  # an unexpected skip
            ("success", "build", "", False),
            ("success", "skip", "skipped", True),  # documentation only
            ("success", "skip", "success", True),
            ("success", "skip", "failure", False),
            ("success", "skip", "cancelled", False),
            ("failure", "build", "success", False),  # the detector failed
            ("failure", "", "skipped", False),
            ("cancelled", "", "skipped", False),
            ("skipped", "", "skipped", False),
            ("", "", "", False),
            ("success", "", "skipped", False),  # no decision
            ("success", "maybe", "skipped", False),
        ]
        for changes, decision, build, ok in cases:
            self.assertEqual(g.verdict(changes, decision, build)[0], ok, (changes, decision, build))

    def test_exit_codes(self):
        run = lambda *a: subprocess.run([sys.executable, "-I", SCRIPT, "verdict", *a], capture_output=True, text=True)
        self.assertEqual(run("--changes", "success", "--decision", "skip", "--build", "skipped").returncode, 0)
        bad = run("--changes", "success", "--decision", "build", "--build", "cancelled")
        self.assertEqual(bad.returncode, 1)
        self.assertIn("FAIL", bad.stdout)


class ClassifyTest(unittest.TestCase):
    """On a real repository: renames, deletions, merge bases and bad bases."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.repo = self.tmp.name
        self.git("init", "-q", "-b", "main")
        self.git("config", "user.email", "test@example.invalid")
        self.git("config", "user.name", "test")
        self.write("engine/src/a.cpp", "a\n")
        self.write("docs/guide.md", "guide\n")
        self.base = self.commit("base")

    def git(self, *args):
        return subprocess.run(["git", *args], cwd=self.repo, capture_output=True, text=True, check=True).stdout.strip()

    def write(self, path, text):
        full = os.path.join(self.repo, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "w", encoding="utf-8") as f:
            f.write(text)

    def commit(self, message):
        self.git("add", "-A")
        self.git("commit", "-q", "-m", message)
        return self.git("rev-parse", "HEAD")

    def classify(self, event, base, head):
        proc = subprocess.run([sys.executable, "-I", SCRIPT, "classify", "--event", event, "--base", base, "--head",
                               head], cwd=self.repo, capture_output=True, text=True)
        out = dict(line.split("=", 1) for line in proc.stdout.splitlines() if "=" in line)
        return proc.returncode, out, proc.stderr

    def test_documentation_only_pull_request_skips(self):
        self.write("docs/guide.md", "changed\n")
        head = self.commit("docs")
        code, out, _ = self.classify("pull_request", self.base, head)
        self.assertEqual((code, out["decision"], out["native"]), (0, "skip", "skip"))

    def test_a_content_change_runs_the_native_job_only(self):
        # A scene renamed in the example adventure: no firmware build, but the native
        # scenarios play that adventure.
        self.write("content/example/scenes.toml", "[drawer]\n")
        base = self.commit("content")
        self.write("content/example/scenes.toml", "[drawer-renamed]\n")
        head = self.commit("rename a scene")
        code, out, err = self.classify("pull_request", base, head)
        self.assertEqual((code, out["decision"], out["native"]), (0, "skip", "run"))
        self.assertIn("content/example/scenes.toml", out["native_reason"])
        self.assertIn("NATIVE", err)

    def test_a_native_harness_change_runs_the_native_job_only(self):
        self.write("firmware/native-experiment/board/board.cpp", "b\n")
        head = self.commit("harness")
        code, out, _ = self.classify("push", self.base, head)
        self.assertEqual((code, out["decision"], out["native"]), (0, "skip", "run"))

    def test_a_firmware_change_runs_both(self):
        self.write("firmware/cardputer/src/main.cpp", "m\n")
        head = self.commit("firmware")
        code, out, _ = self.classify("pull_request", self.base, head)
        self.assertEqual((code, out["decision"], out["native"]), (0, "build", "run"))

    def test_every_build_without_a_comparison_runs_both(self):
        head = self.git("rev-parse", "HEAD")
        for event, base in (("workflow_dispatch", ""), ("push", "0" * 40), ("push", head)):
            _, out, _ = self.classify(event, base, head)
            self.assertEqual((out["decision"], out["native"]), ("build", "run"), (event, base))

    def test_a_rename_out_of_the_engine_builds(self):
        self.git("mv", "engine/src/a.cpp", "docs/a.md")
        head = self.commit("rename")
        code, out, err = self.classify("pull_request", self.base, head)
        self.assertEqual(out["decision"], "build")
        self.assertIn("engine/src/a.cpp", err)

    def test_a_deletion_builds(self):
        self.git("rm", "-q", "engine/src/a.cpp")
        head = self.commit("delete")
        self.assertEqual(self.classify("push", self.base, head)[1]["decision"], "build")

    def test_a_pull_request_compares_from_the_merge_base(self):
        # The base branch moved on with an engine change; the PR only
        # touches docs, so the PR's own diff is documentation only.
        self.git("checkout", "-q", "-b", "pr")
        self.write("docs/guide.md", "pr\n")
        head = self.commit("pr docs")
        self.git("checkout", "-q", "main")
        self.write("engine/src/a.cpp", "main moved\n")
        moved = self.commit("main engine")
        self.assertEqual(self.classify("pull_request", moved, head)[1]["decision"], "skip")

    def test_an_unusable_base_builds(self):
        head = self.git("rev-parse", "HEAD")
        for base in ("0" * 40, "", "1" * 40, "not-a-sha"):
            code, out, _ = self.classify("push", base, head)
            self.assertEqual((code, out["decision"]), (0, "build"), base)

    def test_other_events_build(self):
        head = self.git("rev-parse", "HEAD")
        self.assertEqual(self.classify("workflow_dispatch", "", head)[1]["decision"], "build")

    def test_a_head_that_is_not_in_the_clone_is_an_error(self):
        code, out, err = self.classify("push", self.base, "2" * 40)
        self.assertEqual(code, 2)
        self.assertNotIn("decision", out)

    def test_an_empty_diff_builds(self):
        self.assertEqual(self.classify("push", self.base, self.base)[1]["decision"], "build")

    def test_a_path_with_a_newline_cannot_add_an_output(self):
        self.write("engine/x\ndecision=skip", "x\n")
        head = self.commit("odd name")
        _, out, _ = self.classify("push", self.base, head)
        self.assertEqual(out["decision"], "build")
        self.write("content/y\nnative=skip", "y\n")
        head2 = self.commit("odd content name")
        _, out, _ = self.classify("push", head, head2)
        self.assertEqual((out["decision"], out["native"]), ("skip", "run"))


if __name__ == "__main__":
    unittest.main()

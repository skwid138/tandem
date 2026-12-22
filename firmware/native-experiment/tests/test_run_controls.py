"""evidence/run_controls.py: a control holds only for the reason it names. The judgements are
tested on synthetic results; the audit hook runs for real on a small writer.

    python3 -B -m unittest discover -s firmware/native-experiment/tests -t firmware/native-experiment/tests
"""

import importlib.util
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))


def load(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


rc_mod = load(os.path.join(HERE, "..", "evidence", "run_controls.py"), "run_controls")


def doc(**cases):
    """cases: id=(result, detail)."""
    return {"cases": [{"id": k.replace("_", "."), "result": r, "detail": d} for k, (r, d) in cases.items()]}


TARGET = {"proto.hello": "dump hash"}


class Failure(unittest.TestCase):
    """The fault's target case must fail (or err) for the fault's reason, in a run that
    reports failure, and must pass without the fault."""

    def judge(self, rc, d, base={"proto.hello": "pass"}):
        return rc_mod.judge_failure(rc, d, TARGET, base)[0]

    def test_a_failure_for_the_named_reason_holds(self):
        self.assertIs(self.judge(1, doc(proto_hello=("fail", "c0: dump hash 1 != frame hash 2"))), True)
        self.assertIs(self.judge(1, doc(proto_hello=("error", "dump hash 1 != frame hash 2"))), True)

    def test_a_skip_an_info_an_xfail_or_a_pass_does_not_hold(self):
        for result in ("skip", "info", "xfail", "xpass", "pass"):
            with self.subTest(result):
                self.assertIs(self.judge(1, doc(proto_hello=(result, "dump hash 1 != frame hash 2"))), False)

    def test_a_failure_for_another_reason_does_not_hold(self):
        # Another case's failure (a known upstream one, say) makes the exit 1 on its own.
        self.assertIs(self.judge(1, doc(proto_hello=("fail", "boots the suite didn't cause"))), False)

    def test_a_missing_target_no_results_or_an_exit_other_than_1_does_not_hold(self):
        self.assertIs(self.judge(1, doc(other=("fail", "dump hash"))), False)
        self.assertIs(self.judge(1, None), False)
        for rc in (0, 2, 3, -9):
            with self.subTest(rc=rc):
                self.assertIs(self.judge(rc, doc(proto_hello=("fail", "dump hash"))), False)

    def test_a_target_that_does_not_pass_without_the_fault_is_inconclusive(self):
        for base in ({"proto.hello": "fail"}, {}):
            with self.subTest(base=base):
                holds, why = rc_mod.judge_failure(1, doc(proto_hello=("fail", "dump hash")), TARGET, base)
                self.assertIsNone(holds)
                self.assertIn("without the fault", why)

    def test_without_a_baseline_the_reason_decides(self):
        self.assertIs(self.judge(1, doc(proto_hello=("error", "dump hash")), base=None), True)


class Transparent(unittest.TestCase):
    """The wrapper with no fault changes no case's result, whatever the engine's own failures."""

    def test_the_same_results_hold_even_with_a_known_failure(self):
        d = doc(a=("pass", ""), alloc=("fail", "an upstream failure"))
        self.assertIs(rc_mod.judge_transparent(1, d, 1, doc(a=("pass", "x"), alloc=("fail", "y")))[0], True)

    def test_any_difference_does_not_hold(self):
        d = doc(a=("pass", ""), b=("pass", ""))
        for other_rc, other in ((0, doc(a=("pass", ""), b=("fail", ""))), (0, doc(a=("pass", ""))),
                                (1, d), (0, None)):
            with self.subTest(other=other, rc=other_rc):
                self.assertIs(rc_mod.judge_transparent(0, d, other_rc, other)[0], False)
        self.assertIs(rc_mod.judge_transparent(0, doc(), 0, doc())[0], False)


class Others(unittest.TestCase):
    def test_revision_label_holds_only_when_the_results_flag_the_other_checkout(self):
        tree, other, files = "t" * 40, "o" * 40, ["engine/src/rules.cpp", "firmware/cardputer/src/main.cpp"]
        flagged = {"tandem": other, "native_sources": "differ", "native_sources_differ": list(reversed(files))}
        self.assertIs(rc_mod.judge_revision(other, other, flagged, files)[0], True)
        for name, claimed, revision, expected in (
                ("claims the tree's revision", tree, flagged, files),
                ("says it holds the sources", other, dict(flagged, native_sources="match"), files),
                ("didn't compare", other, dict(flagged, native_sources="not checked"), files),
                ("no flag at all", other, {"tandem": other}, files),
                ("names other files", other, dict(flagged, native_sources_differ=files[:1]), files),
                ("names them as a string", other, dict(flagged, native_sources_differ=", ".join(files)), files),
                ("no results", None, None, files),
                ("nothing to flag", other, dict(flagged, native_sources_differ=[]), [])):
            with self.subTest(name):
                self.assertIs(rc_mod.judge_revision(claimed, other, revision, expected)[0], False)

    def test_a_selector_matching_nothing_must_be_refused_with_exit_2_and_nothing_written(self):
        self.assertIs(rc_mod.judge_refused(2, False)[0], True)
        for rc, written in ((1, False), (3, False), (0, False), (2, True)):
            with self.subTest(rc=rc, written=written):
                self.assertIs(rc_mod.judge_refused(rc, written)[0], False)

    def test_a_killed_suite_leaves_no_results_and_no_process(self):
        self.assertIs(rc_mod.judge_killed(True, False, [])[0], True)
        self.assertIs(rc_mod.judge_killed(True, True, [])[0], False)
        self.assertIs(rc_mod.judge_killed(True, False, [("123", "tandem-fw-native-test")])[0], False)
        # Killed before its long session started: the results half proves nothing.
        holds, why = rc_mod.judge_killed(False, False, [])
        self.assertIsNone(holds)
        self.assertIn("before", why)


HEADLESS = "build-fw-native/platform_headless/tandem-headless"  # the native tree builds it, with its record


def fake_tree(root, binaries):
    """A tree with stub executables at the paths Controls looks for, each with a build record
    (stage-c/build_record.py) naming the tree's stagec.py as its source."""
    stagec = os.path.join(root, "firmware/native-experiment/stage-c/stagec.py")
    os.makedirs(os.path.dirname(stagec))
    open(stagec, "w").close()
    for rel in binaries + [HEADLESS, "build-stagec-oracle/tandem-stagec-oracle"]:
        path = os.path.join(root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write("#!/bin/sh\n")
        os.chmod(path, 0o755)
        with open(path + ".sources", "w") as f:
            f.write(f"tandem-build-record 1\nbinary {rc_mod.sha256(path)} {path}\nsource {rc_mod.sha256(stagec)} {stagec}\n")
    return root


class Backend(unittest.TestCase):
    TOML, D2 = "build-fw-native/tandem-fw-native-test", "build-fw-native/tandem-fw-native-test-d2"

    def test_d2_breaks_the_d2_build_in_the_d2_suite_with_the_toml_build_as_its_control(self):
        with tempfile.TemporaryDirectory() as t:
            tree = fake_tree(t, [self.TOML, self.D2])
            ctl = rc_mod.Controls(tree, t, t, "d2")
            self.assertEqual(ctl.env()["EVIDENCE_REAL"], os.path.join(tree, self.D2))
            argv = ctl.argv("out")
            i = argv.index("--backend")
            self.assertEqual(argv[i:i + 4], ["--backend", "d2", "--control-native", os.path.join(tree, self.TOML)])
            self.assertEqual(argv[argv.index("--native") + 1], rc_mod.WRAPPER)
            # The wrapper has no build record: the suite is told not to look for one...
            self.assertIn("--no-build-record", argv)
            # ...but a run of the real binary itself checks it.
            self.assertNotIn("--no-build-record", ctl.argv("out", native=ctl.native))

    def test_toml_runs_the_suite_as_before(self):
        with tempfile.TemporaryDirectory() as t:
            ctl = rc_mod.Controls(fake_tree(t, [self.TOML]), t, t)
            self.assertEqual(ctl.env()["EVIDENCE_REAL"], os.path.join(t, self.TOML))
            self.assertNotIn("--backend", ctl.argv("out"))
            self.assertNotIn("--control-native", ctl.argv("out"))

    def test_a_binary_its_record_does_not_match_is_refused_as_missing(self):
        for rel in (self.D2, self.TOML, "build-stagec-oracle/tandem-stagec-oracle", HEADLESS):
            with self.subTest(changed=rel), tempfile.TemporaryDirectory() as t:
                tree = fake_tree(os.path.join(t, "tree"), [self.TOML, self.D2])
                with open(os.path.join(tree, rel), "a") as f:
                    f.write("# rebuilt elsewhere\n")
                rc = rc_mod.main(["--tree", tree, "--work", os.path.join(t, "work"), "--backend", "d2"])
                self.assertEqual(rc, 3)

    def test_d2_without_either_test_build_is_a_missing_binary(self):
        for present in ([self.TOML], [self.D2]):
            with self.subTest(present=present), tempfile.TemporaryDirectory() as t:
                tree = fake_tree(os.path.join(t, "tree"), present)
                rc = rc_mod.main(["--tree", tree, "--work", os.path.join(t, "work"), "--backend", "d2"])
                self.assertEqual(rc, 3)


class Exit(unittest.TestCase):
    def test_only_every_control_holding_is_success(self):
        self.assertEqual(rc_mod.exit_code([{"holds": True}, {"holds": True}]), 0)
        for other in (False, None):  # an inconclusive control is not a held one
            with self.subTest(other=other):
                self.assertEqual(rc_mod.exit_code([{"holds": True}, {"holds": other}]), 1)


WRITER = r'''
import os, pathlib, sys
d = sys.argv[1]
fd = os.open(os.path.join(d, "a", "results.json"), os.O_WRONLY | os.O_CREAT | os.O_TRUNC)
os.write(fd, b"{}")
os.close(fd)
open(os.path.join(d, "b", "summary.md"), "w").close()
pathlib.Path(d, "c", "results.json").write_bytes(b"{}")
os.close(os.open(os.fsencode(os.path.join(d, "d", "results.json")), os.O_RDWR | os.O_CREAT))
tmp = os.path.join(d, "e", "results.json.tmp")
open(tmp, "w").close()
os.replace(tmp, os.path.join(d, "e", "results.json"))
open(os.path.join(d, "a", "results.json")).read()
os.close(os.open(os.path.join(d, "a", "results.json"), os.O_RDONLY))
'''


class Audit(unittest.TestCase):
    def test_every_in_place_write_is_logged_and_a_rename_or_a_read_is_not(self):
        with tempfile.TemporaryDirectory() as d:
            for sub in "abcde":
                os.makedirs(os.path.join(d, sub))
            audit, writer, log = (os.path.join(d, n) for n in ("audit.py", "writer.py", "audit.log"))
            with open(audit, "w") as f:
                f.write(rc_mod.AUDIT)
            with open(writer, "w") as f:
                f.write(WRITER)
            open(log, "w").close()
            r = subprocess.run([sys.executable, "-I", "-B", audit, writer, d], capture_output=True, text=True,
                               env=dict(os.environ, EVIDENCE_AUDIT_LOG=log), timeout=60)
            self.assertEqual(r.returncode, 0, r.stderr)
            with open(log) as f:
                # A set, as results_written_in_place reads it: one write can raise the event
                # twice (pathlib on Python 3.9 opens through io.open with os.open as opener).
                logged = sorted({os.path.relpath(p, d) for p in f.read().split()})
        self.assertEqual(logged, ["a/results.json", "b/summary.md", "c/results.json", "d/results.json"])


if __name__ == "__main__":
    unittest.main()

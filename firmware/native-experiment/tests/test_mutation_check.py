"""mutation-check.py: restore() makes the scratch copy of the firmware sources equal the
pristine copy again between mutants, subdirectories (src/test_hooks/) included; a mutant
is killed only by a finished run whose results differ, never by an error or a run that
didn't finish.

    python3 -B -m unittest discover -s firmware/native-experiment/tests -t firmware/native-experiment/tests
"""

import contextlib
import importlib.util
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
import unittest.mock

HERE = os.path.dirname(os.path.abspath(__file__))


def load(filename, name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(HERE, "..", filename))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


mc = load("mutation-check.py", "mutation_check")


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


class Restore(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.pristine = os.path.join(tmp.name, "pristine")
        self.src = os.path.join(tmp.name, "src")
        write(os.path.join(self.pristine, "keyboard.cpp"), "int poll() { return 1; }\n")
        write(os.path.join(self.pristine, "test_hooks", "test_protocol.cpp"), "int feed() { return 2; }\n")
        shutil.copytree(self.pristine, self.src)

    def test_a_tree_with_a_subdirectory_is_restored(self):
        write(os.path.join(self.src, "keyboard.cpp"), "int poll() { return 0; }\n")
        write(os.path.join(self.src, "test_hooks", "test_protocol.cpp"), "int feed() { return 0; }\n")
        mc.restore(self.pristine, self.src)
        self.assertEqual(read(os.path.join(self.src, "keyboard.cpp")), "int poll() { return 1; }\n")
        self.assertEqual(read(os.path.join(self.src, "test_hooks", "test_protocol.cpp")), "int feed() { return 2; }\n")

    def test_a_restored_file_looks_newer_than_the_mutant_build(self):
        # make must rebuild a restored file: copyfile gives it a new mtime, copy2 wouldn't.
        old = 1_000_000_000
        for path in (os.path.join(self.pristine, "keyboard.cpp"), os.path.join(self.src, "keyboard.cpp")):
            os.utime(path, (old, old))
        mc.restore(self.pristine, self.src)
        self.assertGreater(os.stat(os.path.join(self.src, "keyboard.cpp")).st_mtime, old)


class Classify(unittest.TestCase):
    """A mutant is killed by the firmware's behaviour, never by a step that errs."""

    base = {"boot": "pass", "hold-backspace": "pass", "overflow-matrix": "xfail"}

    def outcome(self, **results):
        summary = {"scenarios": [{"name": n, "result": r, "detail": ""} for n, r in dict(self.base, **results).items()]}
        return mc.classify("M1", summary, "after", self.base)[:2]

    def test_a_mutant_whose_only_differences_are_errors_is_inconclusive(self):
        self.assertEqual(self.outcome(boot="error"), ("inconclusive", ["boot:error"]))
        self.assertEqual(self.outcome(boot="error", **{"hold-backspace": "error"})[0], "inconclusive")

    def test_a_real_difference_beside_an_error_is_a_kill(self):
        self.assertEqual(self.outcome(boot="error", **{"hold-backspace": "fail"})[0], "kill")
        self.assertEqual(self.outcome(**{"overflow-matrix": "xpass"})[0], "kill")

    def test_no_difference_survives(self):
        self.assertEqual(self.outcome(), ("survive", []))


class FindingsArePlainChecks(unittest.TestCase):
    """run-experiment.sh gives scenarios 12 and 13 (N2 and N3) as pass or fail, judged by the binary:
    the unmutated copy of sources with the keyboard reader from before #36 fails both, one with #36's
    passes both, and a candidate fix turns the failures into passes. Before: both were expected
    failures before #36 (xfail, then xpass once fixed)."""

    def summary(self, held, errata, matrix, matrix_result=None):
        # The matrix passes with all 12 runs as their scenarios', fails otherwise.
        result = matrix_result or ("pass" if matrix == "12/12" else "fail")
        return {"scenarios": [{"name": "boot", "result": "pass", "detail": ""},
                              {"name": "overflow-held-modifier", "result": held, "detail": ""},
                              {"name": "overflow-errata-model", "result": errata, "detail": ""},
                              {"name": "overflow-matrix", "result": result,
                               "detail": f"{matrix} overflow runs play as their scenarios"}]}

    def test_the_unmutated_copy_before_36_fails_both(self):
        self.assertEqual(mc.classify("BASE", self.summary("fail", "fail", "6/12"), "before-fix", None)[0], "pass")
        for held, errata in (("xfail", "xfail"), ("pass", "fail"), ("fail", "pass")):
            with self.subTest(held=held, errata=errata):
                self.assertEqual(mc.classify("BASE", self.summary(held, errata, "6/12"), "before-fix", None)[0],
                                 "fail")

    def test_the_unmutated_copy_with_36_passes_both(self):
        self.assertEqual(mc.classify("BASE", self.summary("pass", "pass", "12/12"), "fixed", None)[0], "pass")
        for held, errata, matrix in (("xpass", "xpass", "12/12"), ("fail", "pass", "12/12"),
                                     ("pass", "fail", "12/12"), ("pass", "pass", "8/12")):
            with self.subTest(held=held, errata=errata, matrix=matrix):
                self.assertEqual(mc.classify("BASE", self.summary(held, errata, matrix), "fixed", None)[0], "fail")

    def test_a_candidate_fix_turns_the_failures_into_passes(self):
        base = {"boot": "pass", "overflow-held-modifier": "fail", "overflow-errata-model": "fail",
                "overflow-matrix": "fail"}
        self.assertEqual(mc.classify("FIX-N2", self.summary("pass", "fail", "8/12"), "before-fix", base)[0], "fix")
        self.assertEqual(mc.classify("FIX-REC", self.summary("pass", "pass", "12/12"), "before-fix", base)[0], "fix")
        self.assertEqual(mc.classify("FIX-REC", self.summary("pass", "fail", "12/12"), "before-fix", base)[0],
                         "fix-breaks")
        self.assertEqual(mc.classify("FIX-REC", self.summary("pass", "pass", "8/12"), "before-fix", base)[0],
                         "fix-breaks")


class TheMatrixIsRequired(unittest.TestCase):
    """The overflow matrix is a required pass/fail check since the review: the unmutated copy
    with #36's reader passes it (12/12), one from before #36 fails it, and a mutant that breaks
    only some of its runs is killed by the result change. Before: always info, so a lower count
    was never a kill (review defect FW5 survived)."""

    summary = FindingsArePlainChecks.summary

    def test_before_36_the_unmutated_copy_fails_the_matrix_too(self):
        for matrix in ("6/12", "4/12"):
            with self.subTest(matrix=matrix):
                self.assertEqual(mc.classify("BASE", self.summary("fail", "fail", matrix), "before-fix", None)[0],
                                 "pass")
        self.assertEqual(mc.classify("BASE", self.summary("fail", "fail", "6/12", "info"), "before-fix", None)[0],
                         "fail")

    def test_with_36_the_unmutated_copy_must_pass_it(self):
        self.assertEqual(mc.classify("BASE", self.summary("pass", "pass", "12/12"), "fixed", None)[0], "pass")
        for matrix, result in (("12/12", "info"), ("10/12", "fail"), ("12/12", "fail")):
            with self.subTest(matrix=matrix, result=result):
                self.assertEqual(mc.classify("BASE", self.summary("pass", "pass", matrix, result), "fixed", None)[0],
                                 "fail")

    def test_a_mutant_that_breaks_only_matrix_runs_is_killed(self):
        base = {"boot": "pass", "overflow-held-modifier": "pass", "overflow-errata-model": "pass",
                "overflow-matrix": "pass"}
        self.assertEqual(mc.classify("FW5", self.summary("pass", "pass", "6/12"), "fixed", base),
                         ("kill", ["overflow-matrix:fail"], "6/12 overflow runs play as their scenarios"))

    def test_fw5_is_a_mutant_of_the_reader_with_36(self):
        fw5 = {m[0]: m for m in mc.MUTANTS}["FW5"]
        self.assertEqual(sorted(fw5[1]), ["fixed"])
        self.assertEqual(fw5[3], "kill")
        self.assertEqual([e[0] for e in fw5[1]["fixed"]], ["tca8418.cpp"])

    def test_the_recommended_fix_also_makes_the_matrix_pass(self):
        self.assertIn("overflow-matrix:pass", mc.FIXES["FIX-REC"][0])
        self.assertNotIn("overflow-matrix:pass", mc.FIXES["FIX-N2"][0])


SRC = os.path.join(HERE, "..", "..", "cardputer", "src")


class Anchors(unittest.TestCase):
    """Every mutant is an exact text edit of firmware/cardputer/src. An ordinary firmware change
    to a mutated line must show where the registered tests run, not only when someone next runs
    the slow check by hand. The check itself tests every anchor before it builds anything and
    exits 2 with the list. Before: no test looked, and the check built and ran the unmutated
    copy first, then stopped with exit 1 and no report."""

    def test_every_mutant_fits_this_trees_sources(self):
        # Red here means a firmware change moved a mutated line: update the mutant's text.
        self.assertEqual(mc.anchor_problems(SRC, mc.detect_version(SRC)), [])

    def broken_copy(self, work):
        src = os.path.join(work, "src")
        shutil.copytree(SRC, src)
        main_cpp = os.path.join(src, "main.cpp")
        line = mc.GPIO_LATCH.rstrip("\n")
        write(main_cpp, read(main_cpp).replace(line, line + "  // NSS high first"))
        return src

    def test_a_changed_line_names_its_mutants(self):
        with tempfile.TemporaryDirectory() as work:
            src = self.broken_copy(work)
            problems = mc.anchor_problems(src, mc.detect_version(src))
        self.assertEqual([p.split(":")[0] for p in problems], ["M1", "X1"], problems)
        self.assertIn("occurs 0 times in main.cpp", problems[0])

    def test_a_text_that_occurs_twice_is_a_misfit_too(self):
        with tempfile.TemporaryDirectory() as work:
            src = os.path.join(work, "src")
            shutil.copytree(SRC, src)
            main_cpp = os.path.join(src, "main.cpp")
            write(main_cpp, read(main_cpp).replace(mc.GPIO_LATCH, mc.GPIO_LATCH * 2))
            problems = mc.anchor_problems(src, mc.detect_version(src))
        self.assertEqual([p.split(":")[0] for p in problems], ["M1", "X1"], problems)
        self.assertIn("occurs 2 times in main.cpp", problems[0])

    def test_the_check_stops_with_exit_2_before_building(self):
        with tempfile.TemporaryDirectory() as work:
            src = self.broken_copy(work)
            err = io.StringIO()
            argv = ["mutation-check.py", "--headless", "unused", "--work", os.path.join(work, "w"),
                    "--fw-src", src, "--only", "M1"]
            with unittest.mock.patch.object(sys, "argv", argv), contextlib.redirect_stderr(err), \
                    unittest.mock.patch.object(mc, "run", side_effect=AssertionError("built anyway")):
                self.assertEqual(mc.main(), 2)
        self.assertIn("M1: the original text occurs 0 times in main.cpp", err.getvalue())
        self.assertNotIn("X1", err.getvalue())


class UnfinishedRuns(unittest.TestCase):
    """A run that didn't finish says nothing about the mutant: never a kill. The harness's
    exit is recorded with the outcome."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = tmp.name

    def summary(self, **results):
        path = os.path.join(self.tmp, "summary.json")
        scenarios = dict({"boot": "pass"}, **results)
        write(path, json.dumps({"scenarios": [{"name": n, "result": r, "detail": ""} for n, r in scenarios.items()]}))
        return path

    def judge(self, mid, rc, path):
        return mc.judge(mid, rc, path, "before-fix", {"boot": "pass"})

    def test_no_summary_a_timeout_or_a_harness_exit_of_2_or_3_is_inconclusive(self):
        missing = os.path.join(self.tmp, "none", "summary.json")
        for rc, path, why in [(-1, missing, "timed out"), (0, missing, "no summary.json"), (1, missing, "no summary"),
                              (2, self.summary(boot="fail"), "exit 2"), (3, self.summary(boot="fail"), "exit 3"),
                              (139, self.summary(boot="fail"), "exit 139")]:
            with self.subTest(rc=rc, why=why):
                outcome, failed, _, _ = self.judge("M1", rc, path)
                self.assertEqual(outcome, "inconclusive")
                self.assertIn(why, " ".join(failed))

    def test_a_malformed_summary_is_inconclusive(self):
        path = os.path.join(self.tmp, "summary.json")
        for text in ("{", "[]", '{"scenarios": 3}'):
            with self.subTest(text=text):
                write(path, text)
                self.assertEqual(self.judge("M1", 1, path)[0], "inconclusive")

    def test_a_finished_run_is_classified(self):
        self.assertEqual(self.judge("M1", 1, self.summary(boot="fail"))[:2], ("kill", ["boot:fail"]))
        self.assertEqual(self.judge("M1", 0, self.summary())[:2], ("survive", []))

    def test_an_unfinished_base_run_fails(self):
        self.assertEqual(self.judge("BASE", -1, os.path.join(self.tmp, "summary.json"))[0], "fail")

    def test_with_no_finished_base_run_a_mutant_is_inconclusive(self):
        # Every scenario would differ from nothing: that is not a kill.
        outcome, failed, _, _ = mc.judge("M1", 1, self.summary(boot="fail"), "before-fix", {})
        self.assertEqual(outcome, "inconclusive")
        self.assertIn("unmutated copy", " ".join(failed))

    def test_main_records_the_exit_and_counts_no_kill(self):
        # The reviewer's reproduction: the unmutated copy finishes, every mutant times out.
        fw = os.path.join(self.tmp, "fw")
        write(os.path.join(fw, "keyboard.cpp"), "int poll();\n")

        def fake_run(cmd, log):
            if cmd[0] == "cmake":
                return 0
            out = cmd[cmd.index("--out") + 1]
            result = {"BASE.out": "pass", "M2.out": "fail", "M3.out": "fail"}.get(os.path.basename(out))
            if result is None:
                return -1
            write(os.path.join(out, "summary.json"),
                  json.dumps({"scenarios": [{"name": "boot", "result": result, "detail": ""}]}))
            return 0 if result == "pass" else 1

        saved = mc.run, mc.detect_version, mc.MUTANTS
        self.addCleanup(lambda: setattr(mc, "run", saved[0]) or setattr(mc, "detect_version", saved[1])
                        or setattr(mc, "MUTANTS", saved[2]))
        mc.run, mc.detect_version = fake_run, (lambda src: "before-fix")
        # M2 and M3 fail the same way: each is compared with the unmutated copy, not the last mutant.
        mc.MUTANTS = [("M1", [], "a guard", "kill"), ("M2", [], "a guard", "kill"), ("M3", [], "a guard", "kill"),
                      ("M16", [], "a blind spot", "blind")]
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()), \
                unittest.mock.patch.object(sys, "argv", ["mutation-check.py", "--headless", "/nonexistent",
                                                         "--work", os.path.join(self.tmp, "work"), "--fw-src", fw]):
            rc = mc.main()
        report = json.loads(out.getvalue())
        self.assertEqual(rc, 1)
        rows = {r["id"]: r for r in report["results"]}
        self.assertEqual(rows["BASE"]["outcome"], "pass")
        self.assertEqual(rows["BASE"]["runExit"], 0)
        for mid in ("M1", "M16"):
            self.assertEqual((rows[mid]["outcome"], rows[mid]["runExit"], rows[mid]["asExpected"]),
                             ("inconclusive", -1, False))
        for mid in ("M2", "M3"):
            self.assertEqual((rows[mid]["outcome"], rows[mid]["runExit"]), ("kill", 1))
        self.assertEqual((report["meaningfulKills"], report["inconclusive"]), (2, 2))


class Jobs(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = tmp.name

    def test_builds_use_the_jobs_given(self):
        # A caller's --jobs bounds every build, one per mutant. Before: always -j 12.
        fw = os.path.join(self.tmp, "fw")
        write(os.path.join(fw, "keyboard.cpp"), "int poll();\n")
        builds = []

        def fake_run(cmd, log):
            if cmd[:2] == ["cmake", "--build"]:
                builds.append(cmd[cmd.index("-j") + 1])
            if cmd[0] == "cmake":
                return 0
            out = cmd[cmd.index("--out") + 1]
            write(os.path.join(out, "summary.json"),
                  json.dumps({"scenarios": [{"name": "boot", "result": "pass", "detail": ""}]}))
            return 0

        saved = mc.run, mc.detect_version, mc.MUTANTS
        self.addCleanup(lambda: setattr(mc, "run", saved[0]) or setattr(mc, "detect_version", saved[1])
                        or setattr(mc, "MUTANTS", saved[2]))
        mc.run, mc.detect_version = fake_run, (lambda src: "before-fix")
        mc.MUTANTS = [("M1", [], "a guard", "kill")]
        for argv, want in ((["--jobs", "3"], "3"), ([], "12")):
            builds.clear()
            with self.subTest(argv=argv), contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()), \
                    unittest.mock.patch.object(sys, "argv", ["mutation-check.py", "--headless", "/nonexistent",
                                                             "--work", os.path.join(self.tmp, f"work{want}"),
                                                             "--fw-src", fw] + argv):
                mc.main()
            self.assertEqual(builds, [want, want])


if __name__ == "__main__":
    unittest.main()

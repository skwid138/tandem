"""mutation_check.py's suite mutants and deliberate faults: each must change exactly one place
in the suite, or in the firmware or engine, as it is now. A suite edit that removes a mutant's
text, or adds a second copy of it, otherwise shows only when the mutation check stops on that
mutant, minutes into its run; an upstream edit to a faulted line, only when someone runs it."""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SUITE = os.path.join(HERE, "..")
sys.path.insert(0, SUITE)

import mutation_check  # noqa: E402


# In a mutation check's copy of the suite, one mutant is applied, so a copy of that copy
# can't be mutated again: the tests that copy the suite check the mutation check itself, not
# the suite, and are left out there.
IN_MUTANT_COPY = os.path.exists(os.path.join(SUITE, mutation_check.MARKER))
copies = unittest.skipIf(IN_MUTANT_COPY, "a mutant's copy of the suite")


def copy_suite(d):
    dst = os.path.join(d, "suite")
    shutil.copytree(SUITE, dst, ignore=shutil.ignore_patterns("__pycache__"))
    return dst


class SuiteMutants(unittest.TestCase):
    def test_each_suite_mutant_matches_one_place(self):
        # In a mutation copy the applied mutant is marked and left out; the others still hold.
        self.assertEqual(mutation_check.stale_suite_mutants(SUITE), [])

    def test_the_marker_is_the_one_the_tests_look_for(self):
        self.assertEqual(mutation_check.MARKER, "MUTANT")  # test_build_record.py names it too

    def test_ids_are_unique_and_equivalents_exist(self):
        ids = [m[0] for m in mutation_check.SUITE_MUTANTS]
        self.assertEqual(len(ids), len(set(ids)))
        self.assertLessEqual(set(mutation_check.EQUIVALENT), set(ids))

    @copies
    def test_a_second_copy_of_a_mutants_text_is_stale(self):
        mid, file, old, _new, _what = next(m for m in mutation_check.SUITE_MUTANTS if m[0] == "S17")
        with tempfile.TemporaryDirectory() as d:
            suite = copy_suite(d)
            with open(os.path.join(suite, file), "a", encoding="utf-8") as f:
                f.write("\n" + old + "\n")  # only read as text here
            self.assertEqual([s[0] for s in mutation_check.stale_suite_mutants(suite)], ["S17"])

    @copies
    def test_the_applied_mutant_is_left_out_only_where_marked(self):
        mid, file, old, new, _what = mutation_check.SUITE_MUTANTS[0]
        with tempfile.TemporaryDirectory() as d:
            suite = copy_suite(d)
            mutation_check.replace_once(os.path.join(suite, file), old, new)
            self.assertEqual([s[0] for s in mutation_check.stale_suite_mutants(suite)], [mid])
            with open(os.path.join(suite, mutation_check.MARKER), "w") as f:
                f.write(mid + "\n")
            self.assertEqual(mutation_check.stale_suite_mutants(suite), [])

    @copies
    def test_every_mutant_copy_passes_the_staleness_test_itself(self):
        # Else that test would fail in each copy, and every suite mutant would count as
        # killed by the unit tests without any test seeing its fault.
        with tempfile.TemporaryDirectory() as d:
            for mid, file, old, new, _what in mutation_check.SUITE_MUTANTS:
                with self.subTest(mutant=mid):
                    copy = mutation_check.mutant_copy(SUITE, os.path.join(d, mid), mid, file, old, new)
                    self.assertEqual(mutation_check.stale_suite_mutants(copy), [])
                    with open(os.path.join(copy, file), encoding="utf-8") as a, \
                            open(os.path.join(SUITE, file), encoding="utf-8") as b:
                        self.assertNotEqual(a.read(), b.read())

    @copies
    def test_an_equivalent_mutants_copy_passes_its_unit_tests(self):
        # What the mutation check does with each mutant: copy, apply, run the copy's unit
        # tests. An equivalent mutant changes nothing they can see, so they must pass; if a
        # test failed in every copy, every mutant would count as killed by the unit tests.
        mid = next(iter(mutation_check.EQUIVALENT))
        _, file, old, new, _what = next(m for m in mutation_check.SUITE_MUTANTS if m[0] == mid)
        with tempfile.TemporaryDirectory() as d:
            copy = mutation_check.mutant_copy(SUITE, os.path.join(d, mid), mid, file, old, new)
            self.assertEqual(mutation_check.unit_tests(copy), "pass")

    @copies
    def test_the_check_refuses_a_stale_mutant_before_anything_runs(self):
        mid, file, old, _new, _what = mutation_check.SUITE_MUTANTS[0]
        with tempfile.TemporaryDirectory() as d:
            suite = copy_suite(d)
            text = open(os.path.join(suite, file), encoding="utf-8").read()
            with open(os.path.join(suite, file), "w", encoding="utf-8") as f:
                f.write(text.replace(old, old.replace("_", "__", 1), 1))
            r, work = run_check(suite, d)
            self.assertEqual(r.returncode, 1, r.stderr)
            self.assertIn(f"suite mutant {mid}", r.stderr)
            self.assertFalse(os.path.exists(work))


def recorded_tools(d):
    """Unrecorded tools (exit 3) would hide what a test looks for, so these are real, recorded
    files."""
    tools = []
    for name in ("native", "oracle", "headless"):
        p = os.path.join(d, name)
        shutil.copy(sys.executable, p)
        with open(p + ".sources", "w") as f:
            f.write(f"tandem-build-record 1\nbinary {mutation_check.build_record.sha256(p)} {p}\n"
                    f"source {mutation_check.build_record.sha256(__file__)} {os.path.abspath(__file__)}\n")
        tools.append(p)
    return tools


def run_check(suite, d):
    tools = recorded_tools(d)
    work = os.path.join(d, "work")
    r = subprocess.run([sys.executable, "-I", "-B", os.path.join(suite, "mutation_check.py"),
                        "--native", tools[0], "--oracle", tools[1], "--headless", tools[2],
                        "--content", d, "--work", work], capture_output=True, text=True, timeout=60)
    return r, work


class Faults(unittest.TestCase):
    """The deliberate faults edit firmware and engine lines that upstream may change. A fault
    whose text has gone would otherwise surface only when someone runs the check."""

    @copies
    def test_each_fault_matches_one_place_in_the_tree(self):
        # The working tree, as CI checks it out; the check itself reads the committed files.
        def read(path):
            with open(os.path.join(mutation_check.REPO, path), encoding="utf-8") as f:
                return f.read()
        self.assertEqual(mutation_check.stale_faults(read), [])
        firmware = [f for f in mutation_check.FAULTS if f[1].startswith("firmware/cardputer/src/")]
        self.assertGreaterEqual(len(firmware), 3)
        self.assertNotIn(firmware[0][0], mutation_check.OPTIONAL_FAULTS)

    def test_a_fault_gone_or_twice_is_stale_and_only_an_optional_one_may_be_absent(self):
        # Each file as the texts its faults edit, each once (one text can hold another's).
        files = {}
        for _fid, path, edits, _what, _shared in mutation_check.FAULTS:
            files.setdefault(path, []).extend(old for old, _ in edits)
        files = {p: "\n".join(o for o in dict.fromkeys(olds) if not any(o in other for other in olds if other != o))
                 for p, olds in files.items()}
        self.assertEqual(mutation_check.stale_faults(files.get), [])
        optional = next(iter(mutation_check.OPTIONAL_FAULTS))
        path = next(f[1] for f in mutation_check.FAULTS if f[0] == optional)
        cases = {"an optional fault absent": ({path: ""}, []),
                 "an optional fault twice": ({path: files[path] * 2}, [optional]),
                 "a firmware fault absent": ({"firmware/cardputer/src/screen.cpp": ""}, ["D-NO-PUSH"]),
                 "a firmware fault twice": ({"firmware/cardputer/src/screen.cpp":
                                             files["firmware/cardputer/src/screen.cpp"] * 2}, ["D-NO-PUSH"]),
                 "a file that can't be read": ({"firmware/cardputer/src/screen.cpp": None}, ["D-NO-PUSH"])}
        for name, (change, ids) in cases.items():
            with self.subTest(name):
                stale = mutation_check.stale_faults(lambda p: change[p] if p in change else files[p])
                self.assertEqual(sorted({s[0] for s in stale}), ids)

    @copies
    def test_the_check_lists_every_stale_fault_and_builds_nothing(self):
        # A checkout whose committed firmware lost two faults' text: exit 2, both named.
        with tempfile.TemporaryDirectory() as d:
            repo = os.path.join(d, "repo")
            suite = os.path.join(repo, "firmware", "native-experiment", "stage-c")
            shutil.copytree(SUITE, suite, ignore=shutil.ignore_patterns("__pycache__"))
            for _fid, path, _edits, _what, _shared in mutation_check.FAULTS:
                os.makedirs(os.path.dirname(os.path.join(repo, path)), exist_ok=True)
                shutil.copy(os.path.join(mutation_check.REPO, path), os.path.join(repo, path))
            for path, old, new in (("firmware/cardputer/src/screen.cpp", "M5.Display.pushImage(0,",
                                    "M5.Display.pushImage(/*x*/ 0,"),
                                   ("firmware/cardputer/src/sd_storage.cpp",
                                    "std::size_t done = 0;\n  while (done < data.size())",
                                    "std::size_t done{0};\n  while (done < data.size())")):
                with open(os.path.join(repo, path), encoding="utf-8") as f:
                    text = f.read()
                self.assertEqual(text.count(old), 1, path)
                with open(os.path.join(repo, path), "w", encoding="utf-8") as f:
                    f.write(text.replace(old, new))
            # Committed with Git's plumbing: no hooks, no identity from any configuration.
            env = dict(os.environ, GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@example.invalid",
                       GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@example.invalid")
            git = lambda *a: subprocess.run(["git", "-C", repo, *a], capture_output=True, text=True,  # noqa: E731
                                            check=True, env=env).stdout.strip()
            git("init", "-q")
            git("add", "-A")
            git("update-ref", "HEAD", git("commit-tree", git("write-tree"), "-m", "faults moved"))
            r, work = run_check(suite, d)
            self.assertEqual(r.returncode, 2, r.stderr)
            for fid in ("D-NO-PUSH", "D-SAVE-NOTHING"):
                self.assertIn(f"fault {fid}:", r.stderr)
            for fid in ("D-SAVE-SHORT", "D-SAVE-STALE-SCENE", "D-ENG-H2"):
                self.assertNotIn(f"fault {fid}:", r.stderr)
            self.assertFalse(os.path.exists(work))


if __name__ == "__main__":
    unittest.main()

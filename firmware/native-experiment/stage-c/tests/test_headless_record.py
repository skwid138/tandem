"""The runners' use of the build records (build_record.py): stage C, its mutation check and
run-experiment.sh refuse a binary its record doesn't vouch for, tandem-headless included, before
they write anything. The records here are written as the build writes them, without cmake."""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SUITE = os.path.join(HERE, "..")
sys.path.insert(0, SUITE)

import build_record  # noqa: E402

# mutation_check.py copies this suite's folder alone (without run-experiment.sh) and marks the
# copy (mutation_check.MARKER).
IN_MUTANT_COPY = os.path.exists(os.path.join(SUITE, "MUTANT"))


def put(path, text):
    with open(path, "w") as f:
        f.write(text)
    return path


def recorded(path, source):
    """A stub executable at `path` with the build record a build would leave, naming `source`."""
    put(path, "#!/bin/sh\nexit 0\n")
    os.chmod(path, 0o755)
    put(path + ".sources", f"{build_record.HEADER}\nbinary {build_record.sha256(path)} {path}\n"
                           f"source {build_record.sha256(source)} {source}\n")
    return path


@unittest.skipIf(IN_MUTANT_COPY, "a mutant's copy of the suite, without run-experiment.sh")
class HeadlessRecord(unittest.TestCase):
    """tandem-headless makes the references and compiles the D2 cards, so every runner that
    takes --headless checks its build record as it checks the others'. A headless built before
    a change to the package compiler compiles the cards with the old code: the suites then pass
    on cards the tree's own compiler can't make (docs/research/native-stage-c.md, "Build
    records"). Here every other binary matches its record, so a refusal can only be the
    headless's."""

    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d)
        src = put(os.path.join(self.d, "firmware.cpp"), "int main() {}\n")
        self.native = recorded(os.path.join(self.d, "tandem-fw-native-test"), src)
        self.control = recorded(os.path.join(self.d, "tandem-fw-native-test-d2"), src)
        self.oracle = recorded(os.path.join(self.d, "tandem-stagec-oracle"), src)
        self.content = os.path.join(self.d, "content")
        os.makedirs(os.path.join(self.content, "example"))

    def headless(self, state):
        """A headless with no record, or with one its sources no longer match (the compiler
        edited after the headless was linked), or with one that matches."""
        path = os.path.join(self.d, "tandem-headless")
        if state == "no record":
            put(path, "#!/bin/sh\nexit 0\n")
            os.chmod(path, 0o755)
            return path
        writer = put(os.path.join(self.d, "package_writer.cpp"), "// the compiler\n")
        recorded(path, writer)
        if state == "stale":
            put(writer, "// the compiler, changed since the headless was built\n")
        return path

    def runners(self, headless, out):
        py = (sys.executable, "-I", "-B")
        stagec = [*py, os.path.join(SUITE, "stagec.py"), "run", "--native", self.native, "--headless", headless,
                  "--oracle", self.oracle, "--content", self.content, "--out", out]
        return {
            "stagec toml": stagec,
            "stagec d2": stagec + ["--backend", "d2", "--control-native", self.control],
            "mutation_check": [*py, os.path.join(SUITE, "mutation_check.py"), "--native", self.native,
                               "--headless", headless, "--oracle", self.oracle, "--content", self.content,
                               "--work", out],
            "run-experiment": [os.path.join(SUITE, "..", "run-experiment.sh"), "--native", self.native,
                               "--headless", headless, "--out", out],
        }

    def test_every_runner_refuses_a_headless_its_record_does_not_vouch_for(self):
        for state, says in (("no record", "no build record"), ("stale", "changed since it was built")):
            headless = self.headless(state)
            for name in self.runners(headless, None):
                out = os.path.join(self.d, f"out-{state}-{name}".replace(" ", "-"))
                argv = self.runners(headless, out)[name]
                with self.subTest(state=state, runner=name):
                    r = subprocess.run(argv, capture_output=True, text=True, timeout=60)
                    self.assertEqual(r.returncode, 3, r.stderr[-600:])
                    self.assertIn(f"{headless}: ", r.stderr)
                    self.assertIn(says, r.stderr)
                    for other in (self.native, self.control, self.oracle):
                        self.assertNotIn(f"{other}: ", r.stderr)
                    self.assertFalse(os.path.exists(out), "nothing is written before the check")

    def test_a_matching_headless_passes_the_check(self):
        # The same runners get past the record check: stage C then fails on the stubs
        # (they print nothing), never with exit 3.
        headless = self.headless("matching")
        self.assertIsNone(build_record.refusal([self.native, self.control, self.oracle, headless]))
        r = subprocess.run(self.runners(headless, os.path.join(self.d, "out"))["stagec d2"], capture_output=True,
                           text=True, timeout=120)
        self.assertNotEqual(r.returncode, 3, r.stderr[-600:])
        self.assertNotIn("build_record", r.stderr)
        self.assertNotIn("no build record", r.stderr)

    def test_no_build_record_skips_every_check_and_says_so(self):
        headless = self.headless("stale")
        argv = self.runners(headless, os.path.join(self.d, "out"))["stagec toml"]
        r = subprocess.run(argv + ["--no-build-record"], capture_output=True, text=True, timeout=120)
        self.assertNotEqual(r.returncode, 3, r.stderr[-600:])
        self.assertIn("build records not checked", r.stderr)

    def test_a_suite_that_refuses_its_tools_judged_nothing(self):
        # mutation_check runs the suite on each fault's tools; a refusal (exit 3) there is
        # neither a catch nor a kill. It used to read as a crash, which counts as caught.
        import mutation_check
        tools = {"native": self.native, "headless": self.headless("stale"), "oracle": self.oracle}
        args = type("Args", (), {"content": self.content})()
        res = mutation_check.run_suite(SUITE, tools, args, os.path.join(self.d, "out"), 60)
        self.assertEqual(list(res), [mutation_check.REFUSED])
        self.assertIn("changed since it was built", res[mutation_check.REFUSED])
        self.assertEqual(mutation_check.failing(res), [])


class Drivers(unittest.TestCase):
    def test_the_mutation_check_refuses_a_native_build_without_its_record(self):
        # Its wrapper faults run the native build with --no-build-record, so it checks the
        # real binary itself, before anything is built or run.
        with tempfile.TemporaryDirectory() as d:
            work = os.path.join(d, "work")
            r = subprocess.run([sys.executable, "-I", "-B", os.path.join(SUITE, "mutation_check.py"), "--native",
                                sys.executable, "--headless", sys.executable, "--oracle", sys.executable,
                                "--content", d, "--work", work], capture_output=True, text=True, timeout=60)
            self.assertEqual(r.returncode, 3, r.stderr)
            self.assertIn("no build record", r.stderr)
            self.assertFalse(os.path.exists(work))


if __name__ == "__main__":
    unittest.main()

"""run-experiment.sh when its oracle fails: a scenario judged against a reference image that
tandem-headless couldn't make is an error (nothing was judged) and the script exits nonzero.
It is never a fail ("unexpected screens") and never an xfail or a pass by default.
Scenarios 12-13 (findings N2 and N3 before the overflow change, #36) are plain checks of the
binary: pass when play is identical to headless, fail otherwise, never an expected failure.
The script reads no firmware source to judge them. The overflow matrix (14) is required too:
each of its 12 runs must play as its scenario's own run, with the same controller resets,
overflows and lost events, so a warm-reset (CFG=0x03) regression fails it.

Runs the real script on the real binaries, from the root of a Tandem checkout with
build-fw-native/tandem-fw-native and build-fw-native/platform_headless/tandem-headless built
(or TANDEM_FW_NATIVE and TANDEM_HEADLESS naming them); skipped without them. About a
minute in all:

    python3 -B -m unittest discover -s firmware/native-experiment/tests -t firmware/native-experiment/tests
"""

import json
import os
import re
import shutil
import stat
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SCRIPT = os.path.join(HERE, "..", "run-experiment.sh")
NATIVE = os.environ.get("TANDEM_FW_NATIVE", os.path.join(ROOT, "build-fw-native", "tandem-fw-native"))
HEADLESS = os.environ.get("TANDEM_HEADLESS", os.path.join(ROOT, "build-fw-native", "platform_headless", "tandem-headless"))
BUILT = os.access(NATIVE, os.X_OK) and os.access(HEADLESS, os.X_OK)

SRC = os.path.join(ROOT, "firmware", "cardputer", "src")
FINDINGS = ("overflow-held-modifier", "overflow-errata-model")
FOLLOW_THE_READER = FINDINGS + ("overflow-matrix",)
MATRIX = [f"{sc}-{reading}-{cfg}" for sc in ("keyboard-faults", "overflow-after-modifier", "overflow-held-modifier")
          for reading in ("datasheet", "erratum") for cfg in ("00", "03")]
_PLAIN = {}
_KEEP = []


def plain_run():
    """The suite once on the real binaries and oracle: {"exit": n, "rows": {scenario: result},
    "details": {scenario: detail}, "out": its output folder, kept until the tests end}.
    Scenarios 12 and 13 and the matrix give what this build's keyboard reader gives: pass with
    the reader of #36, fail with an older one (a tree from before #36, say)."""
    if not _PLAIN:
        work = tempfile.TemporaryDirectory()
        _KEEP.append(work)
        out = os.path.join(work.name, "out")
        p = subprocess.run([SCRIPT, "--native", NATIVE, "--headless", HEADLESS, "--out", out, "--instances", "3"],
                           capture_output=True, text=True, timeout=600)
        with open(os.path.join(out, "summary.json"), encoding="utf-8") as f:
            scenarios = json.load(f)["scenarios"]
        _PLAIN.update(exit=p.returncode, out=out, rows={s["name"]: s["result"] for s in scenarios},
                      details={s["name"]: s["detail"] for s in scenarios})
    return _PLAIN


def normal(name):
    """What a build gives with a working oracle (README.md, "Scenarios"): every scenario passes,
    and 12, 13 and the matrix follow the binary (plain_run)."""
    return plain_run()["rows"][name] if name in FOLLOW_THE_READER else "pass"


def headless_wrapper(path, script):
    """An executable wrapper around the real tandem-headless, with the build record run-experiment.sh
    asks of every headless: the wrapper's own hash, and the real binary as its one source (so the
    wrapper is refused, not run, if the real one changes under it)."""
    import hashlib
    with open(path, "w", encoding="utf-8") as f:
        f.write(script)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)
    digest = lambda p: hashlib.sha256(open(p, "rb").read()).hexdigest()
    with open(path + ".sources", "w", encoding="utf-8") as f:
        f.write(f"tandem-build-record 1\nbinary {digest(path)} {path}\nsource {digest(HEADLESS)} {HEADLESS}\n")


@unittest.skipUnless(BUILT, "needs tandem-fw-native and tandem-headless built")
class OracleFails(unittest.TestCase):
    def run_suite(self, work, headless, tmpdir):
        out = os.path.join(work, "out")
        env = dict(os.environ, TMPDIR=tmpdir)
        p = subprocess.run([SCRIPT, "--native", NATIVE, "--headless", headless, "--out", out, "--instances", "3"],
                           env=env, capture_output=True, text=True, timeout=600)
        with open(os.path.join(out, "summary.json"), encoding="utf-8") as f:
            summary = json.load(f)
        return p.returncode, {s["name"]: (s["result"], s["detail"]) for s in summary["scenarios"]}, summary

    def assert_only(self, rows, errors, why):
        for name, (result, detail) in rows.items():
            if name in errors:
                self.assertEqual(result, "error", f"{name}: {result} ({detail})")
                self.assertIn(why, detail, name)
            else:
                self.assertEqual(result, normal(name), f"{name}: {result} ({detail})")

    def test_the_library_reference_unmade_is_an_error_for_the_boot_scenarios(self):
        # tandem-headless without --saves makes a temporary saves folder; with TMPDIR
        # gone it can't, and the library reference behind no-card and panic-notice is
        # never written. Before: both "fail (exit 0, or unexpected screens)".
        with tempfile.TemporaryDirectory() as work:
            rc, rows, summary = self.run_suite(work, HEADLESS, os.path.join(work, "no-such-tmp"))
        self.assertNotEqual(rc, 0)
        self.assertFalse(summary["ok"])
        self.assert_only(rows, {"no-card", "panic-notice"}, "cannot create a temporary saves directory")

    def test_a_scenarios_own_reference_unmade_is_an_error_not_an_xfail(self):
        # An oracle that fails for some scenarios' references only: two never written,
        # one written and then failed (an image from a failed run isn't trusted either).
        # Before: overflow-held-modifier reported its expected failure (xfail), and
        # overflow-errata-model and the matrix carried on as if nothing were wrong.
        with tempfile.TemporaryDirectory() as work:
            wrapper = os.path.join(work, "headless")
            headless_wrapper(wrapper, '#!/usr/bin/env bash\n'
                                      'case "$*" in\n'
                                      '  *overflow-after-modifier/ref/*|*overflow-held-modifier/ref/*)\n'
                                      '    echo "tandem-headless: error: oracle down for this test" >&2; exit 5 ;;\n'
                                      '  *keyboard-faults/ref/*)\n'
                                      f'    "{HEADLESS}" "$@"\n'
                                      '    echo "tandem-headless: error: oracle down for this test, after the image" >&2; exit 5 ;;\n'
                                      'esac\n'
                                      f'exec "{HEADLESS}" "$@"\n')
            rc, rows, summary = self.run_suite(work, wrapper, tempfile.gettempdir())
            self.assertTrue(os.path.getsize(os.path.join(work, "out", "keyboard-faults", "ref", "final.png")) > 0)
        self.assertNotEqual(rc, 0)
        self.assert_only(rows, {"keyboard-faults", "overflow-after-modifier", "overflow-held-modifier",
                                "overflow-errata-model", "overflow-matrix"}, "oracle down for this test")


def script_tree(work, src=SRC):
    """A copy of the script, its scenarios and the files it reads, in a scratch Tandem tree
    whose firmware/cardputer/src is src (the real one by default). Returns its folder.
    mutation-check.py is left out: the script doesn't use it."""
    here = os.path.join(work, "firmware", "native-experiment")
    os.makedirs(os.path.join(work, "firmware", "cardputer"))
    shutil.copytree(os.path.join(HERE, "..", "scenarios"), os.path.join(here, "scenarios"))
    shutil.copy2(SCRIPT, os.path.join(here, "run-experiment.sh"))
    os.makedirs(os.path.join(here, "stage-c"))
    shutil.copy2(os.path.join(HERE, "..", "stage-c", "build_record.py"), os.path.join(here, "stage-c"))
    os.symlink(os.path.join(ROOT, "content"), os.path.join(work, "content"))
    os.symlink(os.path.join(ROOT, "firmware", "cardputer", "scripts"),
               os.path.join(work, "firmware", "cardputer", "scripts"))
    os.symlink(src, os.path.join(work, "firmware", "cardputer", "src"))
    return here


@unittest.skipUnless(BUILT, "needs tandem-fw-native and tandem-headless built")
class MissingSnapshots(unittest.TestCase):
    """A scenario that checks a screen was *not* some image must first have the screen.
    Before: with their @snap lines gone, no-card, save-read-error and panic-notice passed,
    their details still claiming the screens were shown (`! cmp` is true for a missing file)."""

    DROPPED = {"no-card-then-insert.keys": "@snap no-card", "save-read-error.keys": "@snap read-error",
               "any-key.keys": "@snap restarted-notice"}

    def test_a_missing_native_snapshot_is_not_a_pass(self):
        with tempfile.TemporaryDirectory() as work:
            here = script_tree(work)
            for name, snap in self.DROPPED.items():
                path = os.path.join(here, "scenarios", name)
                with open(path, encoding="utf-8") as f:
                    lines = f.readlines()
                kept = [ln for ln in lines if ln.strip() != snap]
                self.assertEqual(len(kept), len(lines) - 1, name)
                with open(path, "w", encoding="utf-8") as f:
                    f.writelines(kept)
            out = os.path.join(work, "out")
            p = subprocess.run([os.path.join(here, "run-experiment.sh"), "--native", NATIVE, "--headless", HEADLESS,
                                "--out", out, "--instances", "3"], capture_output=True, text=True, timeout=600)
            with open(os.path.join(out, "summary.json"), encoding="utf-8") as f:
                rows = {s["name"]: s["result"] for s in json.load(f)["scenarios"]}
        self.assertNotEqual(p.returncode, 0)
        for name in ("no-card", "save-read-error", "panic-notice"):
            self.assertEqual(rows[name], "fail", name)
        for name, result in rows.items():
            if name not in ("no-card", "save-read-error", "panic-notice"):
                self.assertEqual(result, normal(name), name)


@unittest.skipUnless(BUILT, "needs tandem-fw-native and tandem-headless built")
class BuildRecord(unittest.TestCase):
    """A binary that doesn't match its build record (stage-c/build_record.py) is refused with
    exit 3 before anything runs: a copy without its record, and one changed after its build."""

    def test_a_binary_its_record_does_not_vouch_for_is_refused(self):
        with tempfile.TemporaryDirectory() as work:
            copy = os.path.join(work, "tandem-fw-native")
            shutil.copy2(NATIVE, copy)
            for label in ("no record", "changed since"):
                if label == "changed since":
                    shutil.copy2(NATIVE + ".sources", copy + ".sources")
                    with open(copy, "ab") as f:
                        f.write(b"\0")
                out = os.path.join(work, "out")
                p = subprocess.run([SCRIPT, "--native", copy, "--headless", HEADLESS, "--out", out],
                                   capture_output=True, text=True, timeout=60)
                self.assertEqual(p.returncode, 3, label)
                self.assertIn("build_record", p.stderr, label)
                self.assertFalse(os.path.exists(out), label)


@unittest.skipUnless(BUILT, "needs tandem-fw-native and tandem-headless built")
class ReferenceHashes(unittest.TestCase):
    """Each scenario names the reference images it was judged against, with their SHA-256, so a
    wrong but valid reference shows in its hash in the summary as well as in the result."""

    def run_suite(self, work, headless):
        out = os.path.join(work, "out")
        subprocess.run([SCRIPT, "--native", NATIVE, "--headless", headless, "--out", out, "--instances", "3"],
                       capture_output=True, text=True, timeout=600)
        with open(os.path.join(out, "summary.json"), encoding="utf-8") as f:
            return out, {s["name"]: s for s in json.load(f)["scenarios"]}

    def test_references_are_named_and_hashed_and_a_wrong_one_shows(self):
        import hashlib
        with tempfile.TemporaryDirectory() as work:
            out, rows = self.run_suite(work, HEADLESS)
            for name, s in rows.items():
                for rel, digest in s["references"].items():
                    with open(os.path.join(out, rel), "rb") as f:
                        self.assertEqual(digest, hashlib.sha256(f.read()).hexdigest(), f"{name}: {rel}")
            self.assertEqual(sorted(rows["overflow-held-modifier"]["references"]),
                             ["overflow-held-modifier/ref/final.png"])
            self.assertEqual(sorted(rows["no-card"]["references"]), ["ref-library/final.png"])
            self.assertEqual(sorted(rows["multi"]["references"]),
                             [f"walk-{r}/ref/final.png" for r in ("archivist", "gardener", "pilot")])
            self.assertEqual(len(rows["overflow-matrix"]["references"]), 3)
            self.assertEqual(rows["host-absent"]["references"], {})
            good = rows["overflow-held-modifier"]["references"]["overflow-held-modifier/ref/final.png"]
        with tempfile.TemporaryDirectory() as work:
            # The review's attack: an oracle that plays one key fewer for this one reference,
            # exits 0 and writes a valid image.
            wrapper = os.path.join(work, "headless")
            headless_wrapper(wrapper, '#!/usr/bin/env bash\nargs=()\nwhile [ $# -gt 0 ]; do\n'
                                      '  if [ "$1" = --keys-file ] && [[ "$2" == *overflow-held-modifier/ref/keys ]]; then\n'
                                      '    sed \'$d\' "$2" > "$2.short"; args+=(--keys-file "$2.short"); shift 2; continue\n'
                                      '  fi\n  args+=("$1"); shift\ndone\n'
                                      f'exec "{HEADLESS}" "${{args[@]}}"\n')
            _, wrong = self.run_suite(work, wrapper)
        held = wrong["overflow-held-modifier"]
        # A plain check: play that differs from the reference fails, whichever reader the build has.
        self.assertEqual(held["result"], "fail")
        self.assertNotEqual(held["references"]["overflow-held-modifier/ref/final.png"], good)


@unittest.skipUnless(BUILT, "needs tandem-fw-native and tandem-headless built")
class FindingsArePlainChecks(unittest.TestCase):
    """Scenarios 12 and 13 are judged by the binary alone. Since #36 they are required passes, and
    a build with the older keyboard reader fails them, so the suite exits 1. Before: the script
    told the reader by exact text in its own tree's sources, so an old reader brought back read
    as an expected failure (xfail), and a reformat of those sources made both an error."""

    def test_they_pass_or_fail_never_as_expected_failures(self):
        plain = plain_run()
        for name in FINDINGS:
            self.assertIn(plain["rows"][name], ("pass", "fail"), name)
        others = {n: r for n, r in plain["rows"].items() if n not in FINDINGS}
        self.assertEqual(others, {n: normal(n) for n in others})
        green = all(plain["rows"][n] == "pass" for n in FOLLOW_THE_READER)
        self.assertEqual(plain["exit"], 0 if green else 1, plain["rows"])

    def test_the_judgement_reads_no_firmware_source(self):
        # The same binaries, judged by a copy of the script in a tree whose firmware sources are
        # an empty folder: the same results and exit. Before: both an error ("version unknown").
        with tempfile.TemporaryDirectory() as work:
            src = os.path.join(work, "empty-src")
            os.makedirs(src)
            here = script_tree(os.path.join(work, "tree"), src)
            out = os.path.join(work, "out")
            p = subprocess.run([os.path.join(here, "run-experiment.sh"), "--native", NATIVE, "--headless", HEADLESS,
                                "--out", out, "--instances", "3"], capture_output=True, text=True, timeout=600)
            with open(os.path.join(out, "summary.json"), encoding="utf-8") as f:
                rows = {s["name"]: s["result"] for s in json.load(f)["scenarios"]}
        self.assertEqual(rows, plain_run()["rows"])
        self.assertEqual(p.returncode, plain_run()["exit"])


def counters(folder):
    with open(os.path.join(folder, "report.json"), encoding="utf-8") as f:
        r = json.load(f)
    return r["serial"]["keyboardResets"], r["serial"]["keyboardOverflows"], r["keyboard"]["lost"]


@unittest.skipUnless(BUILT, "needs tandem-fw-native and tandem-headless built")
class OverflowMatrixIsRequired(unittest.TestCase):
    """The matrix (14) runs the three overflow key scripts under both datasheet readings and both
    boot values of CFG (0x00 power-on, 0x03 warm reset). Each run must play as its scenario's own
    judged run (10, 11 or 12): the same final frame as headless, and the same controller resets,
    overflows and lost events. The matrix passes only with all 12 and names every run that
    doesn't. Before: it was informational and compared the frame alone, so a reader that left
    INT_STAT partly set passed with 12/12 while resetting the controller after every burst under
    CFG=0x03 (review defect FW5)."""

    def test_it_passes_or_fails_never_informational(self):
        plain = plain_run()
        self.assertIn(plain["rows"]["overflow-matrix"], ("pass", "fail"))

    def test_its_verdict_and_named_runs_are_each_runs_own(self):
        # Judged again here from the runs' files, independently of the script.
        plain = plain_run()
        out = plain["out"]
        bad = []
        for cell in MATRIX:
            sc = cell.rsplit("-", 2)[0]
            run, own = os.path.join(out, "matrix", cell), os.path.join(out, sc)
            snap, ref = os.path.join(run, "snaps", "final.png"), os.path.join(own, "ref", "final.png")
            same = os.path.exists(snap) and open(snap, "rb").read() == open(ref, "rb").read()
            if not same or counters(run) != counters(own):
                bad.append(cell)
        detail = plain["details"]["overflow-matrix"]
        self.assertEqual(plain["rows"]["overflow-matrix"], "fail" if bad else "pass", detail)
        self.assertTrue(detail.startswith(f"{12 - len(bad)}/12 "), detail)
        named = re.findall(r"\b((?:keyboard-faults|overflow-after-modifier|overflow-held-modifier)"
                           r"-(?:datasheet|erratum)-0[03])\b", detail)
        self.assertEqual(sorted(named), sorted(bad), detail)


class Usage(unittest.TestCase):
    def test_instances_must_be_at_least_one(self):
        # Before: --instances 0 made the multi scenario pass having run nothing.
        with tempfile.TemporaryDirectory() as work:
            p = subprocess.run([SCRIPT, "--native", NATIVE, "--headless", HEADLESS, "--out",
                                os.path.join(work, "out"), "--instances", "0"],
                               capture_output=True, text=True, timeout=60)
        self.assertEqual(p.returncode, 2, p.stderr)
        self.assertIn("--instances", p.stderr)


if __name__ == "__main__":
    unittest.main()

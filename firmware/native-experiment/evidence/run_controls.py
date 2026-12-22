#!/usr/bin/env -S python3 -I -B
"""Black-box negative controls for native stage C (stage-c/stagec.py).

Each control runs the suite from --tree with one thing broken on purpose (through
native_wrapper.py, or a stale folder, a selector that matches nothing, a kill) and checks
that the suite catches it for that reason: the fault's target case fails or errs with the
fault's symptom in its detail, in a run that exits 1, and passed in the same run without
the fault. A control that "holds" shows the suite catches that fault; one that doesn't is
a false pass, with the evidence in its output; an inconclusive one couldn't tell (its
target fails without the fault too, on this engine). Nothing here changes the suite: its
code is used as it is in the tree. The phrases a target's detail must contain are the
suite's wording at the time of writing: a reworded suite makes a control not hold, with
the detail in the output, never hold by accident.

--tree is a built Tandem tree with the harness merged (README.md, "Running them"; the
checkout itself will do): build-fw-native/ (the test builds and tandem-headless),
build-stagec-oracle/, content/ and firmware/native-experiment/stage-c/. --work is a new or empty scratch folder. --repo-other
is a Tandem checkout at another revision than the tree, whose firmware, engine or harness
files differ from those the native binary was built from (default: the checkout holding
this file), for the revision-label control.

--backend d2 runs the same controls on the compiled-content suite (`stagec.py run --backend
d2`): the real binary is tandem-fw-native-test-d2, and the suite gets the TOML test build as
--control-native. The cases each control targets are in both suites, under the same ids.

The tree's binaries, tandem-headless included, must match their build records
(stage-c/build_record.py): the suite runs them through the wrapper, which has none, so they
are checked here.

Machine output: JSON on stdout ("version": 1). Exit: 0 every control held; 1 at least one
did not hold (a false pass to fix in the suite) or was inconclusive (the JSON tells which);
2 usage; 3 a missing binary, or one that doesn't match its build record.
Python standard library only. No device, no network.
"""

import argparse
import hashlib
import json
import os
import shutil
import signal
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "stage-c"))
import build_record  # noqa: E402
C4 = ("--cases", "stagec.c4.*")  # selects the stage-c session (with C4)
NATIVE = {"toml": "tandem-fw-native-test", "d2": "tandem-fw-native-test-d2"}  # the real binary per --backend
WRAPPER = os.path.join(HERE, "native_wrapper.py")
PYTHON = (sys.executable, "-I", "-B")
# The "open" audit event comes from open(), io.open() and os.open() alike, with the OS flags
# (os.open's mode is None). Any flag that can write, create or truncate counts. One write can
# raise it twice (pathlib on Python 3.9 opens through io.open with os.open as its opener), so
# the log is read as a set of names.
AUDIT = r'''
import os, runpy, sys
log = open(os.environ["EVIDENCE_AUDIT_LOG"], "a")
WRITES = os.O_WRONLY | os.O_RDWR | os.O_APPEND | os.O_CREAT | os.O_TRUNC
def hook(event, args):
    if event != "open" or isinstance(args[0], int):
        return
    try:
        path = os.fsdecode(os.fspath(args[0]))
    except TypeError:
        return
    mode, flags = args[1], args[2]
    writes = flags & WRITES if isinstance(flags, int) else isinstance(mode, str) and any(m in mode for m in "wax+")
    if writes and os.path.basename(path) in ("results.json", "summary.md"):
        log.write(path + "\n")
        log.flush()
sys.addaudithook(hook)
tool = sys.argv[1]
sys.argv = [tool] + sys.argv[2:]
runpy.run_path(tool, run_name="__main__")
'''


class Usage(Exception):
    pass


def exit_code(rows):
    """0 only when every control held: an inconclusive one showed nothing."""
    return 0 if all(r["holds"] is True for r in rows) else 1


# --- the judgements: (holds, observed), holds True, False or None (inconclusive) -------------

def judge_failure(rc, doc, targets, base):
    """The fault's target cases must fail or err for the fault's reason (targets: case id ->
    a phrase its detail must contain), in a run that reports failure (exit 1). base: each
    case's result in the same run without the fault, or None when there is none (then the
    reason alone decides). A target that doesn't pass there can't show the fault."""
    if base is not None:
        off = {k: base.get(k) for k in targets if base.get(k) != "pass"}
        if off:
            return None, "inconclusive: without the fault, " + ", ".join(f"{k}={v}" for k, v in off.items())
    if doc is None:
        return False, "no results"
    cases = {c.get("id"): c for c in doc.get("cases", [])}
    seen, ok = [], rc == 1
    for k, reason in targets.items():
        c = cases.get(k) or {}
        caught = c.get("result") in ("fail", "error") and reason in str(c.get("detail", ""))
        ok = ok and caught
        seen.append(f"{k}={c.get('result')}" + ("" if caught or c.get("result") not in ("fail", "error")
                                                 else f" (not for the fault: no {reason!r} in its detail)"))
    return ok, ", ".join(seen)


def judge_transparent(direct_rc, direct, wrapped_rc, wrapped):
    """The wrapper with no fault gives every case the result the real binary gives, and the
    same exit: whatever the engine's own failures are."""
    a, b = results_of(direct), results_of(wrapped)
    holds = direct is not None and wrapped is not None and bool(a) and a == b and direct_rc == wrapped_rc
    differ = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
    return holds, (f"direct exit {direct_rc}, wrapped exit {wrapped_rc}; {len(b)} case(s), "
                   f"{sum(v == 'pass' for v in b.values())} pass; differ: {differ or 'none'}")


def judge_revision(claimed, other_head, revision, expected):
    """Results of a run told --repo is another checkout than the binaries were built in claim
    that checkout's revision, so they must say it doesn't hold the native binary's sources,
    naming the files that differ (expected: those the control found, never empty)."""
    revision = revision if isinstance(revision, dict) else {}
    status, named = revision.get("native_sources"), revision.get("native_sources_differ")
    holds = (bool(expected) and claimed == other_head and status == "differ" and isinstance(named, list)
             and sorted(named) == sorted(expected))
    return holds, (f"results claim {str(claimed)[:12]} (--repo-other {str(other_head)[:12]}) and say its sources "
                   f"{status}: {len(named) if isinstance(named, list) else named} named, {len(expected)} differ")


def judge_refused(rc, written):
    """A usage refusal: exit 2, and no results file."""
    return rc == 2 and not written, f"exit {rc}; results.json {'written' if written else 'not written'}"


def judge_killed(session_started, written, left):
    """Killed during its long session (so earlier cases were finished): no results file, as
    the run didn't finish, and no device process left running."""
    if not session_started:
        return None, "inconclusive: the suite was killed before its long session started"
    return not written and not left, (f"results.json {'present' if written else 'absent'}; {len(left)} device "
                                      "process(es) still running 2 s after the suite was killed"
                                      + (" (killed by this control)" if left else ""))


def git_head(path):
    r = subprocess.run(["git", "-C", path, "rev-parse", "HEAD"], capture_output=True, text=True, timeout=30)
    return r.stdout.strip() if r.returncode == 0 else None


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def read_results(out):
    try:
        with open(os.path.join(out, "results.json"), encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def results_of(doc):
    return {c["id"]: c["result"] for c in (doc or {}).get("cases", [])}


def png_size(path):
    """(w, h) of a PNG file, or None if it is not one."""
    try:
        with open(path, "rb") as f:
            head = f.read(24)
    except OSError:
        return None
    if len(head) < 24 or head[:8] != b"\x89PNG\r\n\x1a\n" or head[12:16] != b"IHDR":
        return None
    return struct.unpack(">II", head[16:24])


class Controls:
    def __init__(self, tree, work, repo_other, backend="toml"):
        self.tree, self.work, self.repo_other, self.backend = tree, work, repo_other, backend
        self.baselines = {}
        self.native = os.path.join(tree, "build-fw-native", NATIVE[backend])
        # The D2 suite's cases that run the TOML build (--control-native); none is a target.
        self.control = os.path.join(tree, "build-fw-native", NATIVE["toml"]) if backend == "d2" else None
        self.headless = os.path.join(tree, "build-fw-native", "platform_headless", "tandem-headless")
        self.oracle = os.path.join(tree, "build-stagec-oracle", "tandem-stagec-oracle")
        self.stagec = os.path.join(tree, "firmware", "native-experiment", "stage-c", "stagec.py")
        for p in (self.native, self.headless, self.oracle) + ((self.control,) if self.control else ()):
            if not os.access(p, os.X_OK):
                raise FileNotFoundError(f"{p} is not an executable: build the tree first (module docstring)")
        if not os.path.exists(self.stagec):
            raise FileNotFoundError(f"{self.stagec} is missing: --tree is not a tree with the harness merged")
        stale = build_record.refusal([p for p in (self.native, self.control, self.oracle, self.headless) if p])
        if stale:
            raise FileNotFoundError(stale)

    def argv(self, out, *extra, native=None, repo=None):
        backend = ("--backend", "d2", "--control-native", self.control) if self.backend == "d2" else ()
        # The wrapper has no build record; __init__ checked the real binaries' records,
        # tandem-headless's included.
        unrecorded = () if native else ("--no-build-record",)
        return [self.stagec, "run", *backend, *unrecorded, "--native", native or WRAPPER,
                "--headless", self.headless, "--oracle", self.oracle, "--content", os.path.join(self.tree, "content"),
                "--seed", "20261220", "--out", out, "--repo", repo or self.tree, *extra]

    def env(self, fault="none", **extra):
        env = dict(os.environ, EVIDENCE_REAL=self.native, EVIDENCE_FAULT=fault)
        env.update({k: str(v) for k, v in extra.items()})
        return env

    def suite(self, name, *extra, fault="none", env_extra=None, native=None, repo=None, python=PYTHON, timeout=900):
        out = os.path.join(self.work, name)
        t0 = time.monotonic()
        with open(os.path.join(self.work, f"{name}.stderr"), "w") as err:
            r = subprocess.run([*python, *self.argv(out, *extra, native=native, repo=repo)],
                               env=self.env(fault, **(env_extra or {})), stdout=subprocess.DEVNULL, stderr=err,
                               timeout=timeout)
        doc = read_results(out)
        return r.returncode, doc, out, round(time.monotonic() - t0, 1)

    # --- the controls -------------------------------------------------------------------

    def baseline(self, *extra):
        """Each case's result through the wrapper with no fault, for this selection (cached)."""
        if extra not in self.baselines:
            _, doc, _, _ = self.suite(f"baseline-{len(self.baselines) + 1}", *extra)
            self.baselines[extra] = results_of(doc)
        return self.baselines[extra]

    def wrapper_transparent(self):
        drc, ddoc, _, s1 = self.suite("direct", *C4, native=self.native)
        wrc, wdoc, _, s2 = self.suite("wrapper-transparent", *C4)
        self.baselines[C4] = results_of(wdoc)
        holds, why = judge_transparent(drc, ddoc, wrc, wdoc)
        return holds, f"{why}; {s1} + {s2} s"

    def expect_failure(self, name, targets, *extra, fault, env_extra=None, baseline=True):
        base = self.baseline(*extra) if baseline else None
        rc, doc, _, s = self.suite(name, *extra, fault=fault, env_extra=env_extra)
        holds, why = judge_failure(rc, doc, targets, base)
        return holds, f"exit {rc}, {s} s; {why}" + ("" if baseline else " (no run without the fault)")

    def frame_hash_flipped(self):
        return self.expect_failure("frame-hash-flipped", {"proto.hello-and-library": "!= frame hash"}, *C4,
                                   fault="flip-frame-hash")

    def frame_zero(self):
        return self.expect_failure("frame-zero", {"proto.hello-and-library": "frame geometry"}, *C4,
                                   fault="zero-frame")

    def screen_last_row(self):
        return self.expect_failure("screen-last-row", {"proto.hello-and-library": "screen row",
                                                       "stagec.c1.r1-fresh-load": "screen row"}, *C4,
                                   fault="last-screen-row")

    def reboot_mid_switches(self):
        # Power-on 2 is C3b's and C4's; the third switch to r2 is C4's switch 5, which then
        # finds the title screen.
        return self.expect_failure("reboot-mid-switches", {"stagec.c4.ten-switches": "switch 5:"}, *C4,
                                   fault="silent-reboot", env_extra={"EVIDENCE_REBOOT_ON": "text 2",
                                                                     "EVIDENCE_REBOOT_AT": 3,
                                                                     "EVIDENCE_REBOOT_POWERON": 2})

    def reboot_before_reset_stage_c(self):
        # C2's `reset` (the second of power-on 1): an extra boot just before one the suite asked for.
        return self.expect_failure("reboot-before-reset-stage-c",
                                   {"stagec.s3-status-summary": "boots in the logs, the session made"}, *C4,
                                   fault="silent-reboot", env_extra={"EVIDENCE_REBOOT_ON": "reset",
                                                                     "EVIDENCE_REBOOT_AT": 2,
                                                                     "EVIDENCE_REBOOT_POWERON": 1})

    def reboot_before_reset_to_ending(self):
        # The first `reset` of the to-ending session's first power-on (its fifth action).
        return self.expect_failure("reboot-before-reset-to-ending",
                                   {"endurance.both-roles-to-ending": "boots the suite didn't cause"},
                                   "--mode", "deep", "--cases", "endurance.both-roles-to-ending",
                                   fault="silent-reboot", env_extra={"EVIDENCE_REBOOT_ON": "reset",
                                                                     "EVIDENCE_REBOOT_AT": 1,
                                                                     "EVIDENCE_REBOOT_POWERON": 1})

    def session_limit_mid_loop(self):
        # No run without the limit: 5,000 switches take minutes, and the limit is the fault.
        n = 5000
        return self.expect_failure("session-limit-mid-loop", {f"endurance.switches-{n}": "wall-clock limit",
                                                              f"alloc.flat-switches-{n}": "wall-clock limit"},
                                   "--mode", "deep", "--deep-switches", str(n), "--cases", f"endurance.switches-{n}",
                                   "--session-limit-s", "2", fault="none", baseline=False)

    def cases_match_nothing(self):
        rc, _, out, s = self.suite("cases-match-nothing", "--cases", "no.such.case")
        holds, why = judge_refused(rc, os.path.exists(os.path.join(out, "results.json")))
        return holds, f"{why}, {s} s"

    def out_reused(self):
        out = os.path.join(self.work, "out-reused")
        os.makedirs(out)
        old = os.path.join(out, "results.json")
        with open(old, "w") as f:
            json.dump({"version": 1, "suite": "tandem-native-stage-c", "cases": [], "started": "2026-01-01T00:00:00Z"}, f)
        before = sha256(old)
        rc, _, _, s = self.suite("out-reused", *C4)
        after = sha256(old)
        return rc == 2 and before == after, f"exit {rc}, {s} s; the old results.json {'unchanged' if before == after else 'REPLACED'}"

    def revision_label(self):
        tree_head, other_head = git_head(self.tree), git_head(self.repo_other)
        if not tree_head or not other_head or tree_head == other_head:
            return None, f"inconclusive: --repo-other ({other_head}) must be a checkout at another revision than the tree ({tree_head})"
        expected = build_record.differs_at(self.native, self.repo_other)
        if not expected:
            return None, (f"inconclusive: --repo-other ({other_head[:12]}) holds every source the native binary was "
                          f"built from, so results naming its revision are right")
        rc, doc, _, s = self.suite("revision-label", *C4, native=self.native, repo=self.repo_other)
        revision = (doc or {}).get("revision") or {}
        holds, why = judge_revision(revision.get("tandem"), other_head, revision, expected)
        return holds, f"exit {rc}, {s} s; {why}"

    def results_written_in_place(self):
        audit = os.path.join(self.work, "audit.py")
        with open(audit, "w") as f:
            f.write(AUDIT)
        log = os.path.join(self.work, "audit.log")
        open(log, "w").close()
        rc, _, _, s = self.suite("results-written-in-place", *C4,
                                 env_extra={"EVIDENCE_AUDIT_LOG": log},
                                 python=PYTHON + (audit,))
        with open(log) as f:
            direct = sorted({os.path.basename(x) for x in f.read().split()})
        return not direct, f"exit {rc}, {s} s; opened for writing under the final name: {direct or 'nothing'}"

    def failing_run_artifacts(self):
        out = os.path.join(self.work, "screen-last-row")
        doc = read_results(out)
        if doc is None:
            return None, "inconclusive: run screen-last-row first"
        listed = [a for c in doc["cases"] for a in c.get("artifacts", [])]
        missing = [a for a in listed if not os.path.exists(os.path.join(out, a))]
        bad_png = [a for a in listed if a.endswith(".png") and png_size(os.path.join(out, a)) != (240, 135)]
        failing = [c["id"] for c in doc["cases"] if c["result"] != "pass"]
        holds = bool(listed) and not missing and not bad_png and bool(failing)
        return holds, (f"{len(listed)} artifact(s) in a run with {len(failing)} failing case(s); missing {missing}; "
                       f"not a 240x135 PNG {bad_png}")

    def killed_suite(self):
        out = os.path.join(self.work, "killed-suite")
        serial = os.path.join(out, "sessions", "switches-5000", "serial-01.log")
        err = open(os.path.join(self.work, "killed-suite.stderr"), "w")
        p = subprocess.Popen([*PYTHON, *self.argv(out, "--mode", "deep", "--deep-switches", "5000", "--cases",
                                       "endurance.switches-5000", native=self.native)],
                             env=self.env(), stdout=subprocess.DEVNULL, stderr=err)
        # Kill it once the long session's device is talking: the fixture case is finished by
        # then, so a suite that wrote results as it went would have written some.
        deadline = time.monotonic() + 60
        while not os.path.exists(serial) and p.poll() is None and time.monotonic() < deadline:
            time.sleep(0.1)
        started = os.path.exists(serial)
        time.sleep(1.0)
        p.send_signal(signal.SIGKILL)
        p.wait()
        err.close()
        time.sleep(2.0)
        ps = subprocess.run(["ps", "-axo", "pid=,command="], capture_output=True, text=True).stdout
        left = [ln.split(None, 1) for ln in ps.splitlines() if out in ln]
        for pid, _ in left:  # processes this control started, through the suite it killed
            try:
                os.kill(int(pid), signal.SIGKILL)
            except (OSError, ValueError):
                pass
        written = any(os.path.exists(os.path.join(out, n)) for n in ("results.json", "summary.md"))
        return judge_killed(started, written, left)

CONTROLS = [
    ("wrapper-transparent", "the wrapper alone changes no case's result or the exit, compared with the real binary "
                            "run directly: the controls' failures are the faults'", "same"),
    ("frame-hash-flipped", "a frame whose stated hash doesn't match its pixels is never a pass", "fail"),
    ("frame-zero", "a frame that says 0 x 0 is never a pass", "fail"),
    ("screen-last-row", "a changed last screen row (its hash recomputed to match) is caught against the oracle", "fail"),
    ("reboot-mid-switches", "a reboot the suite didn't ask for, mid-way through C4's switches, fails C4", "fail"),
    ("reboot-before-reset-stage-c", "an extra boot just before a planned reset fails the stage-c session "
                                    "(S3's boot count)", "fail"),
    ("reboot-before-reset-to-ending", "an extra boot just before a planned reset fails the to-ending endurance case",
     "fail"),
    ("session-limit-mid-loop", "a session stopped by its time limit mid-loop leaves its cases as errors, not "
                               "passes with a short count", "fail"),
    ("cases-match-nothing", "--cases that select no session is refused (exit 2, nothing written), not a run of "
                            "only the fixture and reference cases", "refused"),
    ("out-reused", "a non-empty --out (old results in it) is refused and the old results are not touched", "refused"),
    ("revision-label", "results that name a checkout which doesn't hold the native binary's sources say so, "
                       "naming the files that differ", "flagged"),
    ("results-written-in-place", "results.json and summary.md are never opened for writing under their final "
                                 "names, by open() or os.open() (a crash then leaves no partial file)", "atomic"),
    ("failing-run-artifacts", "a failing run's listed artifacts exist and its frames are 240x135 PNGs", "present"),
    ("killed-suite", "a suite killed in its long session, with earlier cases finished, leaves no results file and "
                     "no device process", "clean"),
]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 epilog="Exit: 0 every control held; 1 one or more didn't hold or were "
                                        "inconclusive; 2 usage; 3 missing binary.")
    ap.add_argument("--tree", required=True, help="a built tree with the harness merged (module docstring)")
    ap.add_argument("--work", required=True, help="a new or empty scratch folder")
    ap.add_argument("--repo-other", default=os.path.normpath(os.path.join(HERE, "..", "..", "..")),
                    help="a Tandem checkout at another revision than the tree, whose sources the native binary wasn't "
                         "built from (default: this file's)")
    ap.add_argument("--only", help="comma-separated control ids")
    ap.add_argument("--backend", choices=sorted(NATIVE), default="toml",
                    help="the suite to break: toml (default) or d2, the compiled-content suite (docstring)")
    try:
        a = ap.parse_args(argv)
        if os.path.exists(a.work) and os.listdir(a.work):
            raise Usage(f"{a.work} is not empty")
        wanted = [c for c in CONTROLS if not a.only or c[0] in a.only.split(",")]
        if a.only and len(wanted) != len(set(a.only.split(","))):
            raise Usage(f"--only names an unknown control; known: {', '.join(c[0] for c in CONTROLS)}")
        os.makedirs(a.work, exist_ok=True)
        ctl = Controls(os.path.abspath(a.tree), os.path.abspath(a.work), os.path.abspath(a.repo_other), a.backend)
    except Usage as e:
        print(f"run_controls: {e}", file=sys.stderr)
        return 2
    except FileNotFoundError as e:
        print(f"run_controls: {e}", file=sys.stderr)
        return 3
    rows = []
    for cid, proves, expect in wanted:
        print(f"run_controls: {cid}", file=sys.stderr, flush=True)
        try:
            holds, observed = getattr(ctl, cid.replace("-", "_"))()
        except subprocess.TimeoutExpired as e:
            holds, observed = False, f"the suite ran past {e.timeout} s"
        rows.append({"id": cid, "proves": proves, "expect": expect, "holds": holds, "observed": observed})
        print(f"run_controls: {cid}: {'holds' if holds else 'INCONCLUSIVE' if holds is None else 'DOES NOT HOLD'}: "
              f"{observed}", file=sys.stderr, flush=True)
    doc = {"version": 1, "kind": "stage-c-negative-controls", "backend": ctl.backend,
           "tree_revision": git_head(ctl.tree), "native_sha256": sha256(ctl.native), "controls": rows,
           "held": sum(r["holds"] is True for r in rows), "not_held": sum(r["holds"] is False for r in rows),
           "inconclusive": sum(r["holds"] is None for r in rows)}
    print(json.dumps(doc, indent=1))
    return exit_code(rows)


if __name__ == "__main__":
    sys.exit(main())

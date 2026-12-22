#!/usr/bin/env python3
"""Targeted mutation check of the native stage C suite's fail-closed paths, plus deliberate
faults in the code under test that the suite must catch.

Never touches the checkout: every mutant is applied to a copy under --work.

  Suite mutants (S*): each breaks one guard in a copy of stage-c/ (ignore a frame, screen or
  state mismatch, skip a dump check, swallow a timeout, ...). Oracles, in order, stopping at
  the first that kills it:
    U  the suite's unit tests (killed: a failure, or no result within 120 s);
    N  the fast suite against the correct native build (killed: any case's result differs
       from the unmutated suite's, or no result within the time limit);
    F  the fast suite against each deliberate-fault build (killed: the set of failing cases
       differs from the unmutated suite's against that build).
  Deliberate faults (D*): built once each from a copy, the fast suite must fail on them
  beyond what it already fails on the correct build (caught = cases failing on the fault but
  not in the baseline). A fault whose edit doesn't apply to this checkout (its code isn't
  there) is reported as not applicable, not as caught or missed.
    D-NO-PUSH       firmware: the frame never reaches the panel (screen.cpp's pushImage gone);
    D-SAVE-NOTHING  firmware: SdStorage::write reports success and writes nothing;
    D-SAVE-SHORT    firmware: SdStorage::write drops a save's last byte;
    D-SAVE-STALE-SCENE  engine: a save records scene 0, not the current scene (a well-formed
                    record, so the engine's own read-back can't see it);
    D-SAVE-STALE-SCENE-SHARED  the same, built into the oracle and tandem-headless too: the
                    twin then shares the bug, so only the suite's own invariants can see it;
    D-ENG-H2        engine: PR #32's mutant H2 (leaving a role keeps its save slots' data),
                    from engine/tests/mutation_check.py (absent before PR #32: not applicable).
    D-SELF-CUT      the correct build, but the random-kills session's second boot dies by
                    itself at its first save (--power-cut-on-save 0, through a wrapper).

Prints one JSON object ("version": 1). Exit: 0 every deliberate fault caught and every suite
mutant killed or documented as equivalent (EQUIVALENT), 1 otherwise (and, before anything
runs, a suite mutant whose text isn't in the suite exactly once), 2 usage (and, before
anything is built, a fault whose text isn't in its committed file exactly once, each one
listed: OPTIONAL_FAULTS may be absent), 3 a tool is missing or doesn't match its build
record (build_record.py). NATIVE evidence only.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)  # python3 -I leaves the script's folder off the path

import build_record  # noqa: E402

REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

SUITE_MUTANTS = [
    ("S1", "session.py", 'frame_ok = n["frame"]["hash"] == r["frameHash"]', "frame_ok = True",
     "compare ignores a frame mismatch"),
    ("S2", "session.py", 'rows_ok = n["rows"] == ref_rows', "rows_ok = True",
     "compare ignores a screen text mismatch"),
    ("S3", "session.py", "state_ok = native_state == ref_state", "state_ok = True",
     "compare ignores a state mismatch"),
    ("S4", "protocol.py", 'if got != f["hash"]:', "if False:", "a dump's pixels need not hash to its hash"),
    ("S5", "protocol.py", "if int(seq) in chunks:", "if False:", "a dump chunk may arrive twice"),
    ("S6", "protocol.py", 'raise Timeout("no complete line before the deadline")', 'return ""',
     "a read swallows its timeout"),
    ("S7", "protocol.py", "return line[k:] if k > 0 else line", "return line",
     "a line is read whole, not from its last marker"),
    ("S8", "protocol.py", "def validate_terminal(reply, expected_verb):\n",
     "def validate_terminal(reply, expected_verb):\n    return\n", "terminal lines aren't validated"),
    ("S9", "protocol.py", "self.unexpected_boots.append(boot)", "pass", "an unexpected boot isn't recorded"),
    ("S10", "stagec.py", "c.check(len(set(after)) == 1,", "c.check(True,", "live memory may vary across switches"),
    ("S11", "stagec.py", 'case.check(False, f"expected {getattr(kind, \'__name__\', kind)}, the call succeeded")',
     "pass", "an undetected fault passes"),
    ("S12", "stagec.py", "            s.c.resync(timeout=bound + REPLY_HEADROOM_S)\n            c.metric(\"recover_s\"",
     "            c.metric(\"recover_s\"", "no resync after a wire fault"),
    ("S13", "session.py", "same = native_saves == ref", "same = True", "the card's saves aren't compared"),
    ("S15", "stagec.py", "c.check(not kept,", "c.check(True,",
     "a role's leftovers at the role list pass (PR #32's claim unchecked)"),
    ("S14", "stagec.py", "c.check(state_key(look[\"state\"]) == state_key(c3a_state),", "c.check(True,",
     "C3b doesn't compare the resumed state with the saved one"),
    ("S16", "session.py", 'all_ok &= case.check(panel["panel"] == n["frame"]["hash"] and',
     "all_ok &= case.check(True or", "compare ignores what the panel shows"),
    ("S17", "stagec.py", 'points.get("baseline") is None:\n        return run.done(c, "error", "no allocation counts',
     'points.get("baseline") is None:\n        return run.done(c, "skip", "no allocation counts',
     "missing allocation counts are a skip (alloc.flat-*)"),
    ("S18", "stagec.py", "            if c.result is None:\n                self.done(c, \"error\", why)",
     "            if False:\n                self.done(c, \"error\", why)", "a session's unfinished cases aren't settled"),
    ("S19", "stagec.py", "except Exception as e:  # noqa: BLE001  (SessionTimeout",
     "except SessionTimeout as e:  # noqa: BLE001  (SessionTimeout", "only a timeout settles a session's cases"),
    ("S20", "stagec.py", [("c.check(early is None,", "c.check(True,"), ("c.check(code == -signal.SIGKILL,", "c.check(True,")],
     None, "random kills accept a device that died on its own"),
    ("S21", "stagec.py", "n != b and len(a) < len(n) and n.startswith(a)", "b is not None and len(a) < len(b)",
     "any shorter save file counts as torn"),
    ("S22", "stagec.py", 'points["loads"] += 1 if at_roles and ok else 0', 'points["loads"] += 1',
     "a role load counts without `state` showing it"),
    ("S23", "stagec.py", "c.check(at_roles,", "c.check(True,", "a switch need not reach the role list"),
    ("S24", "stagec.py", 'r.add_argument("--oracle", required=True,', 'r.add_argument("--oracle", required=False,',
     "the oracle is optional"),
    ("S25", "session.py", 'return case.check(False, "no reference to compare with',
     'return True or case.check(False, "no reference to compare with', "compare without a reference passes"),
]

# In a suite copy, names the mutant applied to it (stale_suite_mutants leaves it out).
MARKER = "MUTANT"
# run_suite's result when the suite refused a tool (exit 3, no results).
REFUSED = "__refused__"

# Mutants no input of this suite can tell apart from the original, and why.
EQUIVALENT = {
    "S10": "Flatness at the role list is implied by the before-any-role baseline check (S15's guard): "
           "the baseline is required (without it the allocation case is an error), and every role-list "
           "reading must equal it, so readings that vary already fail that check. The flatness check stays "
           "for its own message.",
    "S14": "C3b's resumed state can differ from C3a's only in scene, flags or items. At C3b's point (r1 "
           "at s003) the fixture's role holds no flags (the first is set by s005's action) and the fixture has no "
           "items, and a different scene is a different screen: C3b's own frame check (resumed frame = "
           "frame at the save) and the twin comparison see it. The guard matters for state that doesn't "
           "show; endurance.both-roles-to-ending covers flags across resumes.",
}

# (id, file, edits, what, shared): a shared fault is also built into the reference.
FAULTS = [
    ("D-SAVE-NOTHING", "firmware/cardputer/src/sd_storage.cpp",
     [("  std::size_t done = 0;\n  while (done < data.size()) {", "  std::size_t done = data.size();\n  while (done < data.size()) {")],
     "firmware: a save reports success and writes nothing", False),
    ("D-SAVE-SHORT", "firmware/cardputer/src/sd_storage.cpp",
     [("  while (done < data.size()) {", "  while (done + 1 < data.size()) {"),
      ("data.size() - done);", "data.size() - done - 1);")],
     "firmware: a save drops its last byte", False),
    ("D-SAVE-STALE-SCENE", "engine/src/rules.cpp",
     [("  p.scene = std::string(role.sceneId(state.scene));", "  p.scene = std::string(role.sceneId(0));")],
     "engine: a save records the role's first scene, not the current one (well formed: the read-back passes)",
     False),
    ("D-SAVE-STALE-SCENE-SHARED", "engine/src/rules.cpp",
     [("  p.scene = std::string(role.sceneId(state.scene));", "  p.scene = std::string(role.sceneId(0));")],
     "the same engine fault in the native build, the oracle and tandem-headless (the twin shares it)", True),
    ("D-ENG-H2", "engine/src/game.cpp",
     [("    slots.close();\n    std::string().swap(confirmText);", "    std::string().swap(confirmText);")],
     "engine: leaving a role keeps what its save slots hold of it (PR #32's H2)", False),
    ("D-NO-PUSH", "firmware/cardputer/src/screen.cpp",
     [("  M5.Display.pushImage(0, 0, frame.width(), frame.height(), reinterpret_cast<const lgfx::rgb565_t*>(frame.data()));",
       "  (void)frame;")],
     "firmware: the frame never reaches the panel (frame and dump hash the engine's buffer)", False),
]

# Faults whose code a checkout may not have yet: absent (each edit's text found nowhere), one
# is reported not applicable. Every other fault's text must be in its file exactly once, or
# the check refuses to start (exit 2): an upstream edit to a faulted line, caught before
# anything is built, and by the unit tests in CI (tests/test_mutation_check.py).
OPTIONAL_FAULTS = {"D-ENG-H2": "PR #32's code, absent before it"}

# (id, what, a substring of the device's arguments, extra arguments): the correct build run
# through a wrapper that adds the extra arguments to the matching power-on.
WRAPPER_FAULTS = [
    ("D-SELF-CUT", "the random-kills session's second boot dies by itself at its first save (exit 77)",
     "/sessions/random-kills-3/serial-02.log", ["--power-cut-on-save", "0"]),
]


def log(msg):
    print(msg, file=sys.stderr, flush=True)


def mutant_edits(old, new):
    return old if isinstance(old, list) else [(old, new)]


def stale_suite_mutants(suite_dir, wanted=lambda i: True):
    """Suite mutants whose text isn't in `suite_dir` exactly once: [(id, text, count)]. A
    copy marked with a MARKER file has that mutant applied on purpose, and it is left out."""
    marker = os.path.join(suite_dir, MARKER)
    applied = open(marker, encoding="utf-8").read().strip() if os.path.exists(marker) else None
    stale = []
    for mid, file, old, new, _what in SUITE_MUTANTS:
        if mid == applied or not wanted(mid):
            continue
        with open(os.path.join(suite_dir, file), encoding="utf-8") as f:
            text = f.read()
        stale += [(mid, o, text.count(o)) for o, _ in mutant_edits(old, new) if text.count(o) != 1]
    return stale


def mutant_copy(suite_dir, d, mid, file, old, new):
    """A copy of the suite at `d` with one mutant applied, marked as such."""
    shutil.copytree(suite_dir, d, ignore=shutil.ignore_patterns("__pycache__", MARKER))
    for o, n in mutant_edits(old, new):
        replace_once(os.path.join(d, file), o, n)
    with open(os.path.join(d, MARKER), "w", encoding="utf-8") as f:
        f.write(mid + "\n")
    return d


def replace_once(path, old, new):
    text = open(path, encoding="utf-8").read()
    if text.count(old) != 1:
        raise SystemExit(f"mutation_check: {path}: expected one {old!r}, found {text.count(old)}")
    with open(path, "w", encoding="utf-8") as f:
        f.write(text.replace(old, new))


def committed(path):
    """`path` as the checkout's HEAD has it (what build_fault copies), or None."""
    r = subprocess.run(["git", "-C", REPO, "show", f"HEAD:{path}"], capture_output=True, text=True)
    return r.stdout if r.returncode == 0 else None


def stale_faults(read=committed):
    """Faults whose edits don't each match one place in their file: [(id, path, text, count)],
    count None when the file can't be read. An optional fault absent altogether is not stale."""
    stale = []
    for fid, path, edits, _what, _shared in FAULTS:
        text = read(path)
        counts = [None if text is None else text.count(old) for old, _ in edits]
        if fid in OPTIONAL_FAULTS and all(c == 0 for c in counts):
            continue
        stale += [(fid, path, old, c) for (old, _), c in zip(edits, counts) if c != 1]
    return stale


def applies(path, edits):
    """Whether every edit's text is in the checkout's committed file exactly once."""
    text = committed(path)
    return text is not None and all(text.count(old) == 1 for old, _ in edits)


def wrapper(work, fid, native, match, extra):
    path = os.path.join(work, fid, "native-wrapper")
    os.makedirs(os.path.dirname(path))
    q = lambda a: "'" + a.replace("'", "'\\''") + "'"  # noqa: E731
    with open(path, "w") as f:
        f.write("#!/bin/sh\n"
                f"case \"$*\" in *{q(match)}*) exec {q(native)} \"$@\" {' '.join(map(q, extra))};; esac\n"
                f"exec {q(native)} \"$@\"\n")
    os.chmod(path, 0o755)
    return path


def cmake_build(fid, source, build, target, defines):
    subprocess.run(["cmake", "-S", source, "-B", build, *defines], check=True, capture_output=True)
    r = subprocess.run(["cmake", "--build", build, "--target", target, "-j", "4"], capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit(f"mutation_check: {fid} did not build {target}: {r.stdout[-800:]}{r.stderr[-800:]}")


def build_fault(work, fid, path, edits, libdeps, shared, args):
    """A copy of the checkout's tracked files with the fault, built: {native, headless, oracle}.
    The reference tools are built from the copy only for a shared fault."""
    root = os.path.join(work, fid)
    repo = os.path.join(root, "repo")
    os.makedirs(repo)
    archive = subprocess.run(["git", "-C", REPO, "archive", "HEAD"], capture_output=True, check=True).stdout
    subprocess.run(["tar", "-x", "-C", repo], input=archive, check=True)
    for old, new in edits:
        replace_once(os.path.join(repo, path), old, new)
    build = os.path.join(root, "build")
    cmake_build(fid, os.path.join(repo, "firmware", "native-experiment"), build, "tandem-fw-native-test",
                ["-DCMAKE_BUILD_TYPE=Debug", f"-DM5_LIBDEPS_DIR={libdeps}"])
    tools = {"native": os.path.join(build, "tandem-fw-native-test"), "headless": args.headless, "oracle": args.oracle}
    if shared:
        # The native tree builds tandem-headless with a build record (the suite refuses one
        # without), written by its own target; the oracle comes from its own project.
        cmake_build(fid, os.path.join(repo, "firmware", "native-experiment"), build, "tandem-headless-build-record", [])
        cmake_build(fid, os.path.join(repo, "firmware", "native-experiment", "stage-c", "oracle"),
                    os.path.join(root, "build-oracle"), "tandem-stagec-oracle", [])
        tools["headless"] = os.path.join(build, "platform_headless", "tandem-headless")
        tools["oracle"] = os.path.join(root, "build-oracle", "tandem-stagec-oracle")
    return tools


def run_suite(suite_dir, tools, args, out, limit):
    """{case id: result} of a fast run, or None if it gave no result within `limit` seconds."""
    argv = [sys.executable, "-B", os.path.join(suite_dir, "stagec.py"), "run", "--native", tools["native"],
            "--headless", tools["headless"], "--oracle", tools["oracle"], "--content", args.content, "--out", out,
            "--repo", REPO]
    if tools.get("wrapper"):  # a script, with no build record: main() checked the real binary's
        argv.append("--no-build-record")
    try:
        r = subprocess.run(argv, capture_output=True, text=True, timeout=limit)
    except subprocess.TimeoutExpired:
        return None
    try:
        doc = json.loads(r.stdout)
    except ValueError:
        if r.returncode == 3:
            # A tool the suite refused (missing, or not what its build record says): nothing
            # was judged, so it is neither a catch nor a kill (the callers stop on it).
            return {REFUSED: f"exit 3: {r.stderr.strip()[-300:]}"}
        return {"__crash__": f"exit {r.returncode}: {r.stderr.strip()[-300:]}"}
    return {c["id"]: c["result"] for c in doc["cases"]}


def unit_tests(suite_dir):
    try:
        r = subprocess.run([sys.executable, "-B", "-m", "unittest", "discover", "-s", os.path.join(suite_dir, "tests"),
                            "-t", os.path.join(suite_dir, "tests")], capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired:
        return "timeout"
    return "pass" if r.returncode == 0 else "fail"


def failing(res):
    return sorted(k for k, v in (res or {}).items() if v in ("fail", "error", "xpass") or k == "__crash__")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--native", required=True, help="the correct tandem-fw-native-test")
    ap.add_argument("--headless", required=True)
    ap.add_argument("--oracle", required=True)
    ap.add_argument("--content", required=True)
    ap.add_argument("--work", required=True, help="a new folder")
    ap.add_argument("--libdeps", default=os.path.join(REPO, "firmware", "cardputer", ".pio", "libdeps", "cardputer"))
    ap.add_argument("--only", action="append", default=[], help="run only these mutant or fault ids")
    args = ap.parse_args()
    for tool in (args.native, args.headless, args.oracle):
        if not os.access(tool, os.X_OK):
            log(f"mutation_check: {tool} is not an executable")
            return 3
    args.native, args.headless, args.oracle = map(os.path.abspath, (args.native, args.headless, args.oracle))
    # The wrapper faults run args.native unchecked; tandem-headless compiles the suite's cards.
    stale = build_record.refusal([args.native, args.oracle, args.headless])
    if stale:
        log(f"mutation_check: {stale}")
        return 3
    wanted = lambda i: not args.only or i in args.only  # noqa: E731
    stale = stale_suite_mutants(HERE, wanted)
    if stale:
        for mid, text, n in stale:
            log(f"mutation_check: suite mutant {mid}: its text is in the suite {n} times, not once: {text[:60]!r}")
        return 1
    stale = stale_faults()
    if stale:
        for fid, path, text, n in stale:
            log(f"mutation_check: fault {fid}: its text is in {REPO}'s committed {path} "
                f"{'(unreadable)' if n is None else f'{n} times'}, not once: {text[:60]!r}")
        return 2
    args.content = os.path.abspath(args.content)
    work = os.path.abspath(args.work)
    if os.path.exists(work):
        log(f"mutation_check: {work} exists")
        return 2
    os.makedirs(work)
    t0 = time.monotonic()

    log("baseline: the unmutated suite against the correct build")
    correct = {"native": args.native, "headless": args.headless, "oracle": args.oracle}
    baseline = run_suite(HERE, correct, args, os.path.join(work, "base"), 600)
    if baseline is not None and REFUSED in baseline:
        log(f"mutation_check: the suite refused the correct build's tools: {baseline[REFUSED]}")
        return 3
    if baseline is None or "__crash__" in baseline:
        log(f"mutation_check: the unmutated suite gave no usable result: {baseline}")
        return 1
    base_failing = failing(baseline)
    report = {"version": 1, "evidence": "NATIVE", "baseline_failing": base_failing, "faults": [], "mutants": [],
              "faults_not_applicable": []}
    builds = {}
    faults = [(fid, what, shared, path, edits, None) for fid, path, edits, what, shared in FAULTS] + \
             [(fid, what, False, None, None, (match, extra)) for fid, what, match, extra in WRAPPER_FAULTS]
    for fid, what, shared, path, edits, wrap in faults:
        if not wanted(fid) and not any(m[0] for m in SUITE_MUTANTS if wanted(m[0])):
            continue
        if wrap is None and not applies(path, edits):
            report["faults_not_applicable"].append({"id": fid, "what": what,
                                                    "why": f"its code isn't in this checkout's {path}"})
            log(f"fault {fid}: not applicable here")
            continue
        log(f"fault {fid}: {'building' if wrap is None else 'wrapping the correct build'}")
        if wrap is None:
            tools = build_fault(work, fid, path, edits, args.libdeps, shared, args)
        else:
            tools = dict(correct, native=wrapper(work, fid, args.native, *wrap), wrapper=True)
        res = run_suite(HERE, tools, args, os.path.join(work, f"{fid}-run"), 600)
        if res is not None and REFUSED in res:
            log(f"mutation_check: fault {fid}: the suite refused its tools, so nothing was judged: {res[REFUSED]}")
            return 3
        all_failing = failing(res) if res is not None else ["__no_result__"]
        caught = [k for k in all_failing if k not in base_failing]
        report["faults"].append({"id": fid, "what": what, "shared": shared, "caught": bool(caught),
                                 "failing_cases": caught})
        builds[fid] = (tools, all_failing)
        log(f"fault {fid}: {'caught by ' + ', '.join(caught) if caught else 'NOT CAUGHT'}")

    for mid, file, old, new, what in SUITE_MUTANTS:
        if not wanted(mid):
            continue
        d = mutant_copy(HERE, os.path.join(work, f"suite-{mid}"), mid, file, old, new)
        entry = {"id": mid, "what": what, "killed_by": None}
        u = unit_tests(d)
        if u != "pass":
            entry["killed_by"] = f"U ({u})"
        else:
            res = run_suite(d, correct, args, os.path.join(work, f"{mid}-N"), 420)
            if res is None or res != baseline:
                diff = "no result in time" if res is None else ", ".join(
                    f"{k}: {baseline.get(k)} -> {res.get(k)}" for k in sorted(set(res) | set(baseline))
                    if res.get(k) != baseline.get(k))[:300]
                entry["killed_by"] = f"N ({diff})"
            else:
                for fid, (tools, caught) in builds.items():
                    res = run_suite(d, tools, args, os.path.join(work, f"{mid}-{fid}"), 420)
                    if res is None or failing(res) != caught:
                        entry["killed_by"] = f"F {fid} ({'no result in time' if res is None else failing(res)})"
                        break
        report["mutants"].append(entry)
        log(f"mutant {mid}: {entry['killed_by'] or 'SURVIVED'}")
    report["killed"] = sum(1 for m in report["mutants"] if m["killed_by"])
    report["survived"] = [m["id"] for m in report["mutants"] if not m["killed_by"] and m["id"] not in EQUIVALENT]
    report["equivalent"] = {m["id"]: EQUIVALENT[m["id"]] for m in report["mutants"]
                            if not m["killed_by"] and m["id"] in EQUIVALENT}
    report["equivalent_but_killed"] = [m["id"] for m in report["mutants"] if m["killed_by"] and m["id"] in EQUIVALENT]
    report["faults_missed"] = [f["id"] for f in report["faults"] if not f["caught"]]
    report["wall_s"] = round(time.monotonic() - t0, 1)
    print(json.dumps(report, indent=1))
    ok = not report["survived"] and not report["faults_missed"] and not report["equivalent_but_killed"]
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

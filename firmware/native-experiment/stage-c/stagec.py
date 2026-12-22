#!/usr/bin/env python3
"""Native stage C: an unattended regression suite for the Tandem test build (protocol v2).

Runs hardware stage C's steps (docs/hardware-validation-plan.md) against
tandem-fw-native-test on a synthetic, full-size card: fresh role loads, saves, a software
reset and a power cycle with resume, ten role switches. Every observation point is compared
with a host reference that plays the same keys (tandem-stagec-oracle for frames, screen text
and state; tandem-headless for each boot's last frame and its saves). Faults are injected on
the wire (a byte proxy), in the process (SIGSTOP, SIGKILL, a power cut mid-save) and through
the protocol (`reset` at awkward points, a reset the client didn't ask for); each has a
bounded wait and a verdict.

  run      the suite: --mode fast (seconds) or deep (fast plus endurance and random kills)
  fixture  writes the synthetic fixture (adventure folder) to --out

--backend d2 runs the same cases against the compiled-content build (tandem-fw-native-test-d2)
on compiled-only cards that the tree's own `tandem-headless compile` stages (no role TOML),
with both references reading the same packages, plus D2 controls: each build on the other's
card, and both on a card holding both forms (docs/research/native-d2.md). Every case records
the backend its firmware showed (`backend`, from the content files each boot opened and the
firmware's version) beside the one it expected (`backend_expected`); a difference fails it.

Writes <out>/results.json (shared results format, version 1), <out>/summary.md and PNGs under
<out>/png/, and prints the results JSON on stdout. Exit: 0 no failure, 1 a case failed (or
errored), 2 usage, 3 a binary is missing. NATIVE evidence only: the firmware's logic on a
model of the board, never the device.
"""

import argparse
import datetime
import fnmatch
import hashlib
import json
import os
import random
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import backend  # noqa: E402
import build_record  # noqa: E402
import fixture  # noqa: E402
import results  # noqa: E402
from protocol import LinkClosed, MalformedReply, ProtocolFault, Timeout  # noqa: E402
from session import Session  # noqa: E402
from twin import tree  # noqa: E402

SUITES = {"toml": "tandem-native-stage-c", "d2": "tandem-native-stage-c-d2"}
SUITE = SUITES["toml"]
HERE = os.path.dirname(os.path.abspath(__file__))
# Seconds beyond the fault bound that a reply may take where nothing is being timed: the
# recovery after a wire fault, and the command a stale cut line must not swallow. Recovery
# normally takes 1.5 s at most; one loaded run saw nothing for 6 s. A fault that leaves the
# command unanswered still fails, only later. Detection latency (bound_s) is not affected.
REPLY_HEADROOM_S = 20.0
ATTENTION = (
    "A hardware stage C session needs a person at the device for its physical steps and its "
    "timed key presses in C1-C4. This suite does not replace that session: it is NATIVE evidence "
    "about the firmware's logic, and the device, its card, its USB console and its heap stay "
    "[HW]. What it saves [I]: (1) a regression in what these cases exercise (role loading, "
    "switching, saving, resuming) is caught here in seconds, before a hardware session is "
    "booked, instead of during it; (2) once a device runs the test build, the same steps over "
    "the same protocol replace C1-C4's key presses, leaving the physical steps (card moves, the "
    "unplug) to a person.")


class SessionTimeout(Exception):
    pass


class NotAScene(RuntimeError):
    """The device isn't on a scene where the suite needs its number (a load that landed on an
    error screen, say). The case it happened in fails with what the device shows; the rest of
    the session's cases are errors that name it."""

    def __init__(self, case, what, state):
        self.case = case
        shown = " ".join(f"{k}={v}" for k, v in sorted(state.items()))
        super().__init__(f"{what}: the device isn't on a scene ({shown})"[:300])


def scene_number(state, what, case=None):
    """The number of the scene `state` shows (s012 -> 12); NotAScene if it shows none."""
    scene = state.get("scene", "")
    if state.get("screen") == "scene" and re.fullmatch(r"s\d+", scene):
        return int(scene[1:])
    raise NotAScene(case, what, state)


def fail_not_a_scene(run, e):
    if isinstance(e, NotAScene) and e.case is not None and e.case.result is None:
        run.done(e.case, "fail", str(e))


class Run:
    def __init__(self, args):
        self.args = args
        self.out = os.path.abspath(args.out)
        self.native = os.path.abspath(args.native)
        self.headless = os.path.abspath(args.headless)
        self.oracle = os.path.abspath(args.oracle) if args.oracle else None
        self.backend = getattr(args, "backend", "toml")
        control = getattr(args, "control_native", None)
        self.control_native = os.path.abspath(control) if control else None
        self.active_session = None
        self.provenance = {}
        self.fullsize = {}            # adventure -> role -> summary (fixture.fullsize)
        self.fullsize_sessions = {}   # (adventure, role) -> its walkthrough session
        self.cases = []
        self.planned = {}   # case id -> its Case, registered before its session runs
        self.sessions = []
        self.contents = {}
        self.timings = {}

    def seed_for(self, name):
        return int(hashlib.sha256(f"{self.args.seed}:{name}".encode()).hexdigest()[:8], 16)

    def wanted(self, cid):
        return not self.args.cases or any(fnmatch.fnmatch(cid, p) for p in self.args.cases)

    def register(self, ids):
        """Creates a session's cases before it runs, so a session that dies early still
        reports every one of them (as `error`), never drops them."""
        for cid in ids:
            c = results.Case(cid)
            c.t0 = time.monotonic()
            self.cases.append(c)
            self.planned[cid] = c

    def case(self, cid, expect=None):
        """expect: the backend this case's firmware must show (default: its session's)."""
        c = self.planned.pop(cid, None)
        if c is None:
            c = results.Case(cid)
            c.unplanned = True
            self.cases.append(c)
        c.t0 = time.monotonic()
        c.session = self.active_session
        if expect is not None:
            c.backend_expected = expect
        return c

    def settle(self, registered, why):
        """After a session: a registered case it never finished, or a case it made that
        wasn't in its plan, is an `error`."""
        for c in registered:
            self.planned.pop(c.id, None)
            if c.result is None:
                self.done(c, "error", why)
        for c in self.cases:
            if getattr(c, "unplanned", False):
                c.unplanned = False
                c.finish("error", f"not in its session's plan (a suite defect); {c.result}: {c.detail}"[:400])

    def done(self, case, result=None, detail=None):
        case.metric("wall_s", time.monotonic() - case.t0)
        return case.finish(result, detail)

    def session(self, name, **kw):
        s = Session(self, name, **kw)
        self.sessions.append(s)
        self.active_session = s
        return s

    def finalize_boots(self):
        """A boot that no `reset` or power-on of the suite explains fails every case of its
        session, whatever the case found otherwise, unless the case planned it
        (c.unplanned_boots_ok: it injects one and judges it itself). Over every power-on of
        every session the case used."""
        audits = {}
        for c in self.cases:
            sessions = getattr(c, "sessions", None) or ([c.session] if getattr(c, "session", None) else [])
            boots = [b for s in sessions for b in s.unexpected_boots()]
            recorded = [p for s in sessions for p in audits.setdefault(id(s), s.boot_audit())]
            why = []
            if boots and not getattr(c, "unplanned_boots_ok", False):
                why.append(f"boots the suite didn't cause: {boots[:4]}")
            if recorded:  # counted by the session, so a planned injection is no excuse here
                why.append(f"the bridge recorded boots the suite didn't cause: {'; '.join(recorded)}")
            if why and c.result in ("pass", "info", "xfail", "skip"):
                why = "; ".join(why)
                c.result, c.detail = "fail", (why + "; " + c.detail if c.detail else why)[:500]

    def finalize_backend(self):
        """Every case records the backend its firmware showed and the one it expected; a case
        that passed with the wrong one fails. The evidence is its session's (backend.py): the
        content files every boot opened and every boot's version, never the suite's options.
        A case outside any session sets its own (env.fixture, the reference check). A case
        with several sessions (c.sessions: the builds handing saves over) records each one's,
        joined with "+" in session order when they differ."""
        for c in self.cases:
            sessions = getattr(c, "sessions", None) or ([c.session] if getattr(c, "session", None) else [])
            explicit = getattr(c, "backend_expected", None)
            expected = explicit if explicit and len(sessions) < 2 else (
                join_backends([x.expect for x in sessions]) if sessions else (explicit or self.backend))
            if "backend" not in c.observations:
                if sessions:
                    shown = [x.backend() for x in sessions]
                    c.observe("backend", join_backends([b for b, _ in shown]))
                    c.observe("backend_detail", " | ".join(d for _, d in shown))
                else:
                    c.observe("backend", "none")
                    c.observe("backend_detail", "no session")
            if sessions and "fixture" not in c.observations:
                c.observe("fixture", join_backends([x.fixture for x in sessions]))
            c.observe("backend_expected", expected)
            if c.observations["backend"] != expected and c.result in ("pass", "info", "xfail", "skip"):
                why = f"the firmware showed backend {c.observations['backend']}, expected {expected}"
                c.result, c.detail = "fail", (why + "; " + c.detail if c.detail else why)[:500]


def join_backends(values):
    """One value if they are all the same, else "a+b" in order (duplicates in a row dropped)."""
    out = []
    for v in values:
        if not out or out[-1] != v:
            out.append(v)
    return "+".join(out) if len(set(out)) > 1 else (out[0] if out else "none")


# --- setup ---------------------------------------------------------------------------------

def stage_contents(run):
    """Two adventure roots: `stagec` (the fixture first, then the reference adventures) and
    `reference` (the reference adventures alone, the library the walkthroughs play). With
    --backend d2 those two are compiled-only (staged by `tandem-headless compile`: adventure.toml
    and packages, no role TOML), and the TOML forms stay as `stagec-toml` and `reference-toml`,
    with `stagec-mixed` holding both forms of the same content."""
    base = os.path.join(run.out, "content")
    stagec, ref = os.path.join(base, "stagec"), os.path.join(base, "reference")
    sizes = fixture.write(os.path.join(stagec, fixture.FOLDER))
    for name in ("example", "lighthouse"):
        shutil.copytree(os.path.join(run.args.content, name), os.path.join(stagec, name))
        shutil.copytree(os.path.join(run.args.content, name), os.path.join(ref, name))
    run.contents = {"stagec": stagec, "reference": ref}
    if run.backend == "d2":
        compiled = {}
        for variant, root in (("stagec", stagec), ("reference", ref)):
            out = os.path.join(base, variant + "-d2")
            compiled[variant] = backend.compile_root(run.headless, root, out)
            run.contents[variant + "-toml"] = root
            run.contents[variant] = out
        run.contents["stagec-mixed"] = backend.mixed_root(stagec, run.contents["stagec"],
                                                          os.path.join(base, "stagec-mixed"))
        run.provenance["compile"] = compiled
    # The full-size fixtures: `fullsize` is the TOML form for the TOML backend and the
    # compiled-only form for d2 (then `fullsize-toml` is the TOML form).
    fs, fs_d2 = os.path.join(base, "fullsize"), os.path.join(base, "fullsize-d2")
    run.fullsize, run.fullsize_root = fixture.write_fullsize(fs), fs
    run.provenance["fullsize_compile"] = backend.compile_root(run.headless, fs, fs_d2)
    run.contents["fullsize"] = fs_d2 if run.backend == "d2" else fs
    if run.backend == "d2":
        run.contents["fullsize-toml"] = fs
    return sizes


def case_fixture(run, sizes):
    c = run.case("env.fixture")
    folder = os.path.join(run.contents.get("stagec-toml", run.contents["stagec"]), fixture.FOLDER)
    for name in sorted(sizes):
        with open(os.path.join(folder, name), "rb") as f:
            c.observe(f"{name}.sha256", hashlib.sha256(f.read()).hexdigest())
        c.metric(f"{name}.bytes", sizes[name])
    for role, target in fixture.TARGETS.items():
        c.check(sizes[f"{role}.toml"] == target, f"{role}.toml is {sizes[f'{role}.toml']} B, not {target}")
        c.metric(f"{role}.scenes", fixture.scene_count(role))
    if run.backend == "d2":
        # The compiled cards: what `compile` staged, package by package, and nothing else (no
        # role TOML for a fallback to read).
        for variant, reports in sorted(run.provenance["compile"].items()):
            for adv, rep in sorted(reports.items()):
                c.observe(f"compiled.{variant}.{adv}.adventure.sha256", rep["adventureSha256"])
                for role in rep["roles"]:
                    key = f"compiled.{variant}.{adv}.{role['package']}"
                    c.observe(key + ".sha256", role["packageSha256"])
                    c.observe(key + ".source_sha256", role["sourceSha256"])
                    c.metric(key + ".bytes", role["packageBytes"])
            root = run.contents[variant]
            toml = [os.path.join(d, f) for d in os.listdir(root) for f in os.listdir(os.path.join(root, d))
                    if f.endswith(".toml") and f != "adventure.toml"]
            c.check(not toml, f"the compiled {variant} card holds role TOML: {toml[:3]}")
            pkgs = [f for d in os.listdir(root) for f in os.listdir(os.path.join(root, d)) if f.endswith(".tpk")]
            c.check(len(pkgs) == sum(len(r["roles"]) for r in reports.values()), f"{variant}: packages {pkgs}")
        c.observe("backend", "d2" if not c.failures else "mixed")
        c.observe("backend_detail", "compiled-only cards staged by tandem-headless compile")
    else:
        c.observe("backend", "toml")
        c.observe("backend_detail", "TOML cards")
    for variant in sorted(run.contents):
        if not variant.startswith("fullsize"):   # fullsize.fixture records those
            c.observe(f"fixture.{variant}", backend.tree_digest(run.contents[variant]))
    run.done(c)


# --- helpers for cases ---------------------------------------------------------------------

def expect_fault(case, kind, fn, *args, bound_s=None, **kwargs):
    """Runs fn, which must raise a ProtocolFault of `kind` (a class or tuple); records the
    latency and checks it against bound_s. Returns the exception or None."""
    t0 = time.monotonic()
    try:
        fn(*args, **kwargs)
    except kind as e:
        dt = time.monotonic() - t0
        case.metric("detect_s", dt)
        case.observe("detected", e.kind)
        if bound_s is not None:
            case.check(dt <= bound_s, f"detected after {dt:.2f} s, over the {bound_s} s bound")
        return e
    except ProtocolFault as e:
        case.check(False, f"expected {getattr(kind, '__name__', kind)}, got {type(e).__name__}: {e}")
        return e
    case.check(False, f"expected {getattr(kind, '__name__', kind)}, the call succeeded")
    return None


def state_key(st):
    return (st["screen"], st["role"], st["scene"], tuple(st["flags"]), tuple(st["items"]))


def native_live(s):
    """(live_n, live_b) from the bridge's `native` verb. An `err` (no such verb: an older
    bridge, or a device) raises: the counts are required, never quietly skipped."""
    n = s.c.native()
    return int(n["live_n"]), int(n["live_b"])


def is_role_list(st):
    return st["screen"] == "title" and st["role"] == "-"


def resume_r1(s):
    """After a boot: library -> the fixture -> r1, settled."""
    s.navigate(1, 1)


def roles_then_r1(s):
    """After a boot: library -> the fixture's role list, where live memory is read before any
    role of this boot was loaded -> r1. Returns that reading and whether a load was seen (the
    role list, then r1's scene)."""
    s.play(["text 1", "sync"])
    at_roles = is_role_list(s.c.state())
    before = native_live(s)
    s.play(["text 1", "sync"])
    st = s.c.state()
    return before, at_roles and st["screen"] == "scene" and st["role"] == "r1"


# --- stage C -------------------------------------------------------------------------------

def stage_c(run):
    """C0-plug, C1, C2, C3a, C3b (power cycle), C4 (ten switches) on one card."""
    s = run.session("stage-c")
    cases = {}
    try:
        c = cases["hello"] = run.case("proto.hello-and-library")
        hello = s.on()
        c.observe("hello.proto", hello["proto"])
        c.observe("hello.fw", hello["fw"])
        c.check(hello["proto"] == "2", "proto is not 2")
        c.check("-test" in hello["fw"], f"fw {hello['fw']} is not a test build")
        c.check(("-d2" in hello["fw"]) == (run.backend == "d2"),
                f"fw {hello['fw']} is not the {run.backend} build")
        c.check(hello["mode"] == "playing", f"mode={hello['mode']}")
        c.check(hello["reset"] == "poweron", f"a fresh process reports reset={hello['reset']}")
        look = s.look("c0.library")
        c.check(look["screen"]["source"] == "game" and len(look["rows"]) == 13,
                f"screen source={look['screen']['source']} rows={len(look['rows'])}")
        c.check(look["frame"]["w"] == "240" and look["frame"]["h"] == "135" and look["frame"]["disp_w"] == "240"
                and look["frame"]["disp_h"] == "135", f"frame geometry {look['frame']}")
        c.check(look["state"]["screen"] == "library", f"state screen={look['state']['screen']}")
        s.compare(c, ["c0.library"], pngs=["c0.library"])
        run.done(c)

        boots = [hello["boot"]]

        def fresh_load(cid, label, role_key, role):
            c = cases[label] = run.case(cid)
            h = s.reset()
            c.check(h["reset"] == "sw" and h["boot"] not in boots, f"after reset: reset={h['reset']} boot={h['boot']}")
            boots.append(h["boot"])
            c.check(s.c.state()["screen"] == "library", "the boot didn't start on the library")
            s.navigate(1, role_key)
            look = s.look(label)
            st = look["state"]
            c.check((st["screen"], st["role"]) == ("scene", role), f"landed on {st['screen']}/{st['role']}/{st['scene']}")
            s.compare(c, [label], pngs=[label])
            run.done(c)

        fresh_load("stagec.c1.r1-fresh-load", "c1.r1", 1, "r1")
        fresh_load("stagec.c2.r2-fresh-load", "c2.r2", 2, "r2")

        c = cases["c3a"] = run.case("stagec.c3a.r1-three-saves")
        h = s.reset()
        boots.append(h["boot"])
        s.navigate(1, 1)
        start = s.c.state()
        start_scene = start["scene"]
        n0 = scene_number(start, "after loading r1", c)
        s.act()
        # The middle action goes in through the engine seam (`ekey`, `etext`), the others
        # through the keyboard controller, so a seam that drops its events fails here.
        s.play(["ekey enter", "etext 1", "sync"])
        s.act()
        look = s.look("c3a.r1")
        c3a_state = look["state"]
        c.check(c3a_state["scene"] == f"s{n0 + 3:03d}", f"three actions from {start_scene} reached {c3a_state['scene']}")
        saves = s.card_saves()
        c.observe("card.saves", ",".join(sorted(saves)))
        c.check(any(k.endswith("slot0/r1.sav") for k in saves) and any(k.endswith("slot1/r1.sav") for k in saves),
                f"saves on the card: {sorted(saves)}")
        s.compare(c, ["c3a.r1"], pngs=["c3a.r1"])
        run.done(c)

        c = cases["c3b"] = run.case("stagec.c3b.power-cycle-resume")
        code, h = s.cycle("unplug")
        c.observe("power_off.exit", code if code is not None else "none")
        c.check(h["reset"] == "poweron" and h["boot"] not in boots, f"after the power cycle: reset={h['reset']} boot={h['boot']}")
        boots.append(h["boot"])
        c.check(s.c.state()["screen"] == "library", "the boot didn't start on the library")
        s.navigate(1, 1)
        look = s.look("c3b.r1")
        c.check(state_key(look["state"]) == state_key(c3a_state),
                f"resumed {state_key(look['state'])}, saved {state_key(c3a_state)}")
        c.check(look["frame"]["hash"] == s.looks["c3a.r1"]["frame"]["hash"],
                "the resumed frame differs from the frame at the save")
        s.compare(c, ["c3b.r1"], pngs=["c3b.r1"])
        run.done(c)

        c = cases["c4"] = run.case("stagec.c4.ten-switches")
        h = s.reset()
        boots.append(h["boot"])
        before, loaded = roles_then_r1(s)
        points = switch_loop(s, c, switches=10, label="c4", sample_every=1, baseline=before, first_load=loaded)
        s.leave_to_roles()
        look = s.look("c4.end-roles")
        c.check(look["state"]["screen"] == "title", f"the end: {look['state']['screen']}")
        s.compare(c, points["labels"] + ["c4.end-roles"], pngs=["c4.end-roles"])
        c.metric("role_loads", points["loads"])
        c.check(points["loads"] == 11, f"{points['loads']} role loads seen, expected 11 (r1 plus ten switches)")
        run.done(c)

        alloc_case(run, "alloc.flat-10-switches", points, warmup=1)
        if run.backend == "d2":
            residency_case(run, "d2.package-held-whole", points)
            freed_case(run, "d2.package-freed-on-leave", points, package_bytes(run))
        s.close()
        saves_case(run, "stagec.saves-match-reference", s)
        status_case(run, "stagec.s3-status-summary", s, boots=len(boots))
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, cases, e)


def switch_loop(s, c, switches, label, sample_every=1, look_every=None, baseline=None, first_load=False):
    """From a settled r1 scene: `switches` role switches, alternating r2 and r1 (Esc, 3, role,
    each settled). Records live memory at every role list and after every load; `baseline`
    is the role list's before any role of this boot was loaded. A load counts only when
    `state` shows it: the role list, then the role's scene (`first_load`: r1's, seen before)."""
    first = s.c.state()
    expected = {"r1": (first["scene"], first["flags"]), "r2": None}
    points = {"loads": 1 if first_load else 0, "roles": [], "scenes": {"r1": [native_live(s)], "r2": []},
              "labels": [], "consistency": [], "baseline": baseline, "pairs": []}
    if baseline is not None and first_load:
        points["pairs"].append(("r1", baseline, points["scenes"]["r1"][0]))
    t0 = time.monotonic()
    current = "r1"
    for i in range(1, switches + 1):
        s.leave_to_roles()
        at_roles = is_role_list(s.c.state())
        c.check(at_roles, f"switch {i}: Esc, 3 didn't reach the role list")
        m = s.c.mem()
        live = native_live(s)
        points["roles"].append(live)
        # The firmware's own figure (mem) against the board's count (native): no allocation
        # happens between the two (the idle loop and `mem` allocate nothing).
        points["consistency"].append(int(m["heap_total"]) - int(m["heap_free"]) == live[1])
        target = "r2" if current == "r1" else "r1"
        s.play([f"text {1 if target == 'r1' else 2}", "sync"])
        st = s.c.state()
        role_list_live = live
        ok = st["role"] == target and st["screen"] == "scene"
        points["loads"] += 1 if at_roles and ok else 0
        if expected[target] is None:
            expected[target] = (st["scene"], st["flags"])
        ok = ok and (st["scene"], st["flags"]) == expected[target]
        c.check(ok, f"switch {i}: {st['screen']}/{st['role']}/{st['scene']}, expected {target} at {expected[target]}")
        points["scenes"][target].append(native_live(s))
        points["pairs"].append((target, role_list_live, points["scenes"][target][-1]))
        if i % (look_every or sample_every) == 0:
            lab = f"{label}.switch-{i:04d}"
            s.look(lab, dump=False, mem=False)
            points["labels"].append(lab)
        current = target
    points["wall_s"] = time.monotonic() - t0
    c.metric("switches", switches)
    c.metric("switch_wall_s_mean", points["wall_s"] / max(switches, 1))
    return points


def alloc_case(run, cid, points, warmup=1):
    """Live memory at equivalent points stays flat across switches (PR #32's engine claim),
    in the native board's counting of the firmware's operator new/delete."""
    c = run.case(cid)
    if not points["roles"] or any(p is None for p in points["roles"]) or points.get("baseline") is None:
        return run.done(c, "error", "no allocation counts (the bridge's `native` verb): required, not skipped")
    roles = points["roles"]
    c.metric("role_list.live_n.first", roles[0][0])
    c.metric("role_list.live_b.first", roles[0][1])
    c.metric("role_list.live_n.last", roles[-1][0])
    c.metric("role_list.live_b.last", roles[-1][1])
    after = roles[warmup:] or roles
    c.metric("role_list.live_b.spread", max(b for _, b in after) - min(b for _, b in after))
    c.metric("role_list.live_n.spread", max(n for n, _ in after) - min(n for n, _ in after))
    c.metric("role_list.live_b.growth_per_switch", (roles[-1][1] - roles[0][1]) / max(len(roles) - 1, 1))
    c.check(len(set(after)) == 1, f"live memory at the role list varies after {warmup} switch(es): "
                                  f"{sorted(set(after))[:4]}...")
    for role, pts in points["scenes"].items():
        pts = [p for p in pts if p is not None]
        if len(pts) > 1 + warmup:
            later = pts[warmup:]
            c.metric(f"{role}.live_b.spread", max(b for _, b in later) - min(b for _, b in later))
            c.check(len(set(later)) == 1, f"{role} loaded at the same scene: live memory varies {sorted(set(later))[:4]}")
    c.check(all(points["consistency"]), "the board's live_b != mem's heap_total - heap_free at some role list")
    base = points["baseline"]
    # PR #32: leaving a role keeps nothing made for it. The role list after leaving holds
    # exactly what it held before any role of this boot was loaded.
    c.metric("role_list.before_any_role.live_n", base[0])
    c.metric("role_list.before_any_role.live_b", base[1])
    kept = [(n - base[0], b - base[1]) for n, b in roles if (n, b) != base]
    c.metric("role_list.kept_b.max", max((b for _, b in kept), default=0))
    c.check(not kept, f"leaving a role kept memory: the role list held {kept[0][0]} block(s), {kept[0][1]} B "
                      f"more than before any role was loaded" if kept else "")
    c.observe("model", "NATIVE: operator new/delete counted by the virtual board, no fragmentation, not the ESP heap")
    return run.done(c)


def package_bytes(run, variant="stagec", adventure=fixture.FOLDER):
    """{role: package bytes} as `compile` reported them for the staged card."""
    rep = run.provenance["compile"][variant][adventure]
    return {r["role"]: r["packageBytes"] for r in rep["roles"]}


def residency_case(run, cid, points, sizes=None):
    """The compiled build holds a role's package whole, in one block, for the role's life
    (ImageSource): each load adds at least the package's bytes and only a few blocks to live
    memory at the role list. A TOML parse can't look like this (it builds the role's model:
    a hundred blocks or more for the fixture's roles), so this also shows the compiled reader
    ran. sizes: {role: package bytes} (default: the capacity fixture's). In the native
    board's counting; not the ESP heap."""
    c = run.case(cid)
    sizes = sizes or package_bytes(run)
    if not points["pairs"]:
        return run.done(c, "error", "no role loads measured")
    seen = {}
    for role, (n0, b0), (n1, b1) in points["pairs"]:
        dn, db = n1 - n0, b1 - b0
        seen.setdefault(role, []).append((dn, db))
        c.check(db >= sizes[role], f"{role}: a load added {db} B, less than its {sizes[role]} B package")
        c.check(db - sizes[role] <= 1024, f"{role}: a load added {db} B, over 1 KiB more than its package")
        c.check(dn <= 8, f"{role}: a load added {dn} blocks (a parse, not one package block?)")
    # Loads after the first can differ by what the role list still held of the role before
    # (alloc.flat-* judges that); each load is bounded on its own.
    for role, values in sorted(seen.items()):
        c.metric(f"{role}.load.blocks.max", max(n for n, _ in values))
        c.metric(f"{role}.load.bytes.min", min(b for _, b in values))
        c.metric(f"{role}.load.bytes.max", max(b for _, b in values))
        c.metric(f"{role}.package.bytes", sizes[role])
    c.metric("loads_measured", len(points["pairs"]))
    c.observe("model", "NATIVE: operator new/delete counted by the virtual board, no fragmentation, not the ESP heap")
    return run.done(c)


def freed_case(run, cid, points, sizes):
    """The compiled build frees the role's package when the role is left: at every role list
    after a leave, live memory is less than 1 KiB above the role list's before any role of
    the boot was loaded, where a kept package (sizes: {role: bytes}) would add its whole size.
    alloc.flat-* asks for exactly nothing kept; this asks only that the package block went,
    so it holds where an engine keeps a few small blocks. Native board counting."""
    c = run.case(cid)
    base, roles = points.get("baseline"), points["roles"]
    if base is None or not roles or any(p is None for p in roles):
        return run.done(c, "error", "no allocation counts (the bridge's `native` verb): required, not skipped")
    kept = [b - base[1] for _, b in roles]
    c.metric("leaves", len(roles))
    c.metric("kept_b.max", max(kept))
    c.metric("package_b.min", min(sizes.values()))
    bad = [(i + 1, k) for i, k in enumerate(kept) if k >= 1024]
    c.check(not bad, f"after leave {bad[0][0]} the role list held {bad[0][1]} B more than before any role "
                     f"(packages are {min(sizes.values())} B or more)" if bad else "")
    c.observe("model", "NATIVE: operator new/delete counted by the virtual board, no fragmentation, not the ESP heap")
    return run.done(c)


def saves_case(run, cid, s):
    c = run.case(cid)
    if s.twin.disabled:
        return run.done(c, "error", "no reference: the save files were not compared")
    c.metric("boots_compared", len(s.save_checks))
    for boot, same, detail in s.save_checks:
        c.check(same, f"boot {boot}: the card's save files differ from the reference's: {detail}")
    final = s.card_saves()
    for name, data in sorted(final.items()):
        c.observe(f"{name}.sha256", hashlib.sha256(data).hexdigest())
    # C6: nothing on the card changed outside /tandem/saves.
    c.check(sorted(os.listdir(s.card)) == ["tandem"], f"the card's top level: {sorted(os.listdir(s.card))}")
    c.check(set(os.listdir(os.path.join(s.card, "tandem"))) <= {"adventures", "saves"},
            f"/tandem holds {sorted(os.listdir(os.path.join(s.card, 'tandem')))}")
    c.check(tree(os.path.join(s.card, "tandem", "adventures")) == tree(s.twin.content),
            "the adventures on the card changed")
    return run.done(c)


def status_case(run, cid, s, boots):
    """Stage C's S3 natively: Tandem's own status_summary.py over every boot's serial log."""
    c = run.case(cid)
    script = os.path.join(run.repo, "firmware", "cardputer", "scripts", "status_summary.py")
    logs = sorted(os.path.join(s.dir, f) for f in os.listdir(s.dir) if f.startswith("serial-") and f.endswith(".log"))
    if not os.path.exists(script) or not logs:
        return run.done(c, "skip", "no status_summary.py in the checkout, or no serial logs")
    r = subprocess.run([sys.executable, "-I", "-B", script, *logs], capture_output=True, text=True, timeout=120)
    try:
        summary = json.loads(r.stdout)
    except ValueError:
        return run.done(c, "error", f"status_summary.py printed no JSON (exit {r.returncode})")
    reasons = [b.get("reset") for b in summary.get("evidence", {}).get("boot_reasons", [])]
    c.metric("boots", len(reasons))
    c.check(len(reasons) == boots, f"{len(reasons)} boots in the logs, the session made {boots}")
    c.check(set(reasons) <= {"poweron", "usb", "sw"}, f"boot reasons {reasons}")
    c.check(summary.get("resets") == [], f"crash resets {summary.get('resets')}")
    c.check(summary.get("dropped") == 0, f"dropped={summary.get('dropped')}")
    c.check(summary.get("display") == ["240x135"], f"display {summary.get('display')}")
    c.check(len(summary.get("firmware", [])) == 1, f"firmware {summary.get('firmware')}")
    c.check(summary.get("unparsed") == 0, f"unparsed={summary.get('unparsed')}")
    c.check(summary.get("problems") == [], f"problems {summary.get('problems')}")
    refused = [ln for f in logs for ln in open(f, encoding="latin-1") if "[tandem] status " in ln
               and "flash_refused=0 " not in ln]
    c.check(not refused, f"{len(refused)} status line(s) with flash_refused other than 0")
    c.observe("boot_reasons", ",".join(reasons))
    c.observe("firmware", ",".join(summary.get("firmware", [])))
    c.observe("native_note", "ev=slow lines need time to pass during computation, which it doesn't natively: "
                             "role loads are counted from `state` (C4's role_loads) instead")
    return run.done(c)


def abort(run, s, cases, e):
    """A session stopped early: its unfinished cases become `error`, never a hang."""
    fail_not_a_scene(run, e)
    msg = f"{type(e).__name__}: {e}"
    results.stderr(f"stagec: session {s.name} stopped: {msg}")
    for case in run.cases:
        if case.result is None:
            run.done(case, "error", msg[:400])
    try:
        s.close()
    except Exception as e2:  # noqa: BLE001  (the session is already broken; report, don't mask)
        results.stderr(f"stagec: closing {s.name}: {e2}")


# --- the reference adventures --------------------------------------------------------------

def walkthrough(run, cid, keys_name, cut_line):
    """The walkthrough shape, with screen text: the first `cut_line` lines,
    a look, `reset`, back to the role, a look, the rest, a look."""
    s = run.session(cid.split(".", 1)[1], variant="reference")
    c = run.case(cid)
    try:
        path = os.path.join(run.repo, "firmware", "native-experiment", "scenarios", keys_name)
        lines = [ln for ln in open(path, encoding="utf-8").read().splitlines() if ln.strip() and not ln.lstrip().startswith("#")]
        first, rest = commands_for(lines[:cut_line]), commands_for(lines[cut_line:])
        s.on()
        s.play(first)
        before = s.look("cut")
        s.reset()
        role_key = "1" if "archivist" in keys_name else "2"
        s.play(["text 1", "sync", f"text {role_key}", "sync"])
        resumed = s.look("resumed")
        c.check((resumed["state"]["role"], resumed["state"]["scene"], resumed["state"]["flags"], resumed["state"]["items"])
                == (before["state"]["role"], before["state"]["scene"], before["state"]["flags"], before["state"]["items"]),
                f"resumed {state_key(resumed['state'])} != before the reset {state_key(before['state'])}")
        s.play(rest)
        s.look("end")
        s.compare(c, ["cut", "resumed", "end"], pngs=["end"])
        c.metric("commands", len(first) + len(rest))
        s.close()
        for boot, same, detail in s.save_checks:
            c.check(same, f"boot {boot}: saves differ from the reference: {detail}")
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def commands_for(lines):
    """tandem-headless key-script lines to protocol commands: runs of keys and text one
    command each, every run of waits one `sync`."""
    import shlex
    cmds = []
    for line in lines:
        for w in shlex.split(line.split(" #", 1)[0]):
            if w.startswith("wait:"):
                if not cmds or cmds[-1] != "sync":
                    cmds.append("sync")
            elif w.startswith("type:"):
                cmds.append("text " + w[5:])
            else:
                cmds.append("key " + w)
    if not cmds or cmds[-1] != "sync":
        cmds.append("sync")
    return cmds


# --- faults --------------------------------------------------------------------------------

def fault_power_cut(run, cid, cut_at, actions_before):
    """--power-cut-on-save: the process dies at a save's truncating open (a power cut
    mid-save). The next power-on must resume at the last complete save (ADR-0004: the
    previous or the newest record, never nothing)."""
    s = run.session(cid.split(".", 1)[1])
    c = run.case(cid)
    try:
        s.on(once_args=["--power-cut-on-save", str(cut_at)])
        resume_r1(s)
        for _ in range(actions_before):
            s.act()
        before = s.c.state()
        # The cut action: sent without the twin (on the device it never completed).
        t0 = time.monotonic()
        try:
            s.c.cmd("key enter", timeout=5)
            s.c.cmd("text 1", timeout=5)
            s.c.cmd("sync 20000", timeout=10)
            c.check(False, "the device answered after the cut save")
        except (LinkClosed, Timeout) as e:
            c.metric("detect_s", time.monotonic() - t0)
            c.observe("detected", e.kind)
        code = s.dev.wait_exit(5)
        c.observe("exit", code if code is not None else "none")
        c.check(code == 77, f"exit {code}, expected 77 (the board's power cut)")
        c.observe("torn", ",".join(f"{k}={len(v)}" for k, v in sorted(s.card_saves().items())))
        s.lost_power()
        s.on()
        resume_r1(s)
        first = s.c.state()
        if cut_at == 0:
            # No good save existed before the cut: the role starts over and says so (ADR-0004
            # promises the previous good save only when there was one).
            rows = s.c.screen()["rows"]
            notice = " ".join(r.strip() for r in rows[1:3])
            c.observe("notice", notice)
            c.check(first["screen"] == "message" and "could not be read" in notice,
                    f"after a cut first save: {first['screen']} {notice!r}")
            s.c.cmd("key enter", timeout=5)  # "Any key: continue"; the reference never saw it
            s.sync()
        else:
            c.check(first["screen"] == "scene", f"after the cut: {first['screen']}, expected the scene")
        look = s.look("resumed")
        c.check(state_key(look["state"]) == state_key(before),
                f"resumed {state_key(look['state'])}, the last complete save was {state_key(before)}")
        s.act()
        after = s.look("after")
        c.check(after["state"]["scene"] != look["state"]["scene"], "the next action didn't move on")
        s.compare(c, ["resumed", "after"], pngs=["resumed"])
        s.close()
        c.observe("saves_after", ",".join(f"{k}={len(v)}" for k, v in sorted(s.card_saves().items())))
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def fault_freeze(run, thaw):
    cid = "fault.freeze-then-thaw" if thaw else "fault.freeze-unresponsive"
    s = run.session(cid.split(".", 1)[1])
    c = run.case(cid)
    try:
        s.on()
        resume_r1(s)
        s.act()
        before = s.c.state()
        boot = s.c.boot
        s.dev.freeze()
        bound = run.args.fault_timeout
        expect_fault(c, Timeout, s.c.state, timeout=bound, bound_s=bound + 1.0)
        if thaw:
            s.dev.thaw()
            hello = s.c.resync(timeout=5)
            c.check(hello["boot"] == boot, "the boot id changed over a freeze")
            c.check(not s.c.unexpected_boots, f"unexpected boots {s.c.unexpected_boots}")
            st = s.c.state()
            c.check(state_key(st) == state_key(before), f"after the thaw {state_key(st)} != {state_key(before)}")
        else:
            t0 = time.monotonic()
            try:
                s.c.resync(timeout=bound)
                c.check(False, "a frozen device answered the resync")
            except Timeout:
                c.metric("resync_detect_s", time.monotonic() - t0)
            c.observe("verdict", "unresponsive: resync timed out")
            code, hello = s.cycle("unplug", confirm=False)  # frozen: it can't answer a hello
            c.observe("power_off.exit", code if code is not None else "none")
            c.check(hello["reset"] == "poweron", f"reset={hello['reset']}")
            resume_r1(s)
            st = s.c.state()
            c.check(state_key(st) == state_key(before), f"resumed {state_key(st)} != saved {state_key(before)}")
        s.look("recovered")
        s.compare(c, ["recovered"])
        s.close()
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def proxy_faults(run):
    """Malformed responses on the wire, one fault per case, each followed by recovery and a
    check that the device's answers equal the clean ones."""
    s = run.session("proxy", proxy=True)
    try:
        s.on()
        resume_r1(s)
        clean = {"state": state_key(s.c.state()), "frame": s.c.frame()["hash"]}
        fields, _, _, _ = s.c.dump()
        clean["dump"] = fields["hash"]
        bound = run.args.fault_timeout

        def recover_and_verify(c):
            # Untimed, so recorded: a stall under the headroom passes, and shows only here.
            t0 = time.monotonic()
            s.c.resync(timeout=bound + REPLY_HEADROOM_S)
            c.metric("recover_s", time.monotonic() - t0)
            st = state_key(s.c.state())
            fr = s.c.frame()["hash"]
            c.check(st == clean["state"], f"after recovery: state {st} != {clean['state']}")
            c.check(fr == clean["frame"], f"after recovery: frame {fr} != {clean['frame']}")

        def one(cid, rule, action, expect=None, verify_dump=False):
            c = run.case(cid)
            if not run.wanted(cid):
                run.cases.remove(c)
                return
            stray0, cut0 = s.c.stray, s.c.cut_segments
            s.dev.faults.arm(rule)
            if expect is None:
                t0 = time.monotonic()
                value = action()
                c.metric("call_s", time.monotonic() - t0)
                c.check(value == clean[action.__name__], f"{action.__name__} gave {value}, clean {clean[action.__name__]}")
            else:
                expect_fault(c, expect, action, bound_s=bound + 1.0)
            c.check(rule.fired == rule.times, f"the fault fired {rule.fired} of {rule.times} times")
            recover_and_verify(c)
            if verify_dump:
                c.check(s.c.dump()[0]["hash"] == clean["dump"], "the dump after recovery differs")
            c.metric("stray_lines", s.c.stray - stray0)
            c.metric("cut_segments", s.c.cut_segments - cut0)
            c.observe("fault", rule.kind)
            run.done(c)

        from faultproxy import Rule

        def frame():
            return s.c.frame(timeout=bound)["hash"]

        def state():
            return state_key(s.c.state(timeout=bound))

        def dump():
            return s.c.dump(timeout=bound + 5, attempts=1)[0]["hash"]

        one("fault.proxy.truncate-terminal", Rule("truncate", r" ok frame ", keep=27), frame, expect=MalformedReply)
        one("fault.proxy.truncate-dump-chunk", Rule("truncate", r" dump 3 ", keep=70), dump, expect=MalformedReply,
            verify_dump=True)
        one("fault.proxy.garbage-lines", Rule("garbage", r"\] test \d+ ", times=2, count=40), state)
        one("fault.proxy.corrupt-dump-chunk", Rule("corrupt", r" dump 5 ", count=6), dump, expect=MalformedReply,
            verify_dump=True)
        # A corruption that stays well formed: v2 lines carry no checksum, so the client
        # can't see it; only a comparison (here with the clean value) can.
        c = run.case("fault.proxy.corrupt-terminal-value")
        if run.wanted(c.id):
            rule = s.dev.faults.arm(Rule("corrupt", r" ok frame hash=", count=1, alphabet="0123456789abcdef",
                                         start_after="hash="))
            got = frame()
            c.check(rule.fired == 1, "the fault didn't fire")
            c.observe("client_accepted", "yes" if got != clean["frame"] else "unchanged")
            c.observe("verdict", "undetectable by the protocol; caught by comparison" if got != clean["frame"]
                      else "the corruption left the value unchanged")
            recover_and_verify(c)
            run.done(c, "info" if not c.failures else "fail")
        else:
            run.cases.remove(c)
        nid = s.c.next_id
        one("fault.proxy.stray-partial-line", Rule("partial", r" ok state ", text=f"[tandem] test {nid} ok st"), state)
        one("fault.proxy.duplicate-terminal", Rule("duplicate", r" ok state "), state)
        one("fault.proxy.duplicate-dump-chunk", Rule("duplicate", r" dump 2 "), dump, expect=MalformedReply,
            verify_dump=True)
        # Within: the client's bound for this call is the delay plus 2 s more than the usual
        # bound, so scheduler jitter on a loaded machine can't turn "within" into "past" (the
        # delay still has to be waited out, and the reply still accepted). Past: 1.5 s beyond.
        within = min(0.8, bound / 2)

        def frame_within():
            return s.c.frame(timeout=within + bound + 2.0)["hash"]
        frame_within.__name__ = "frame"   # compared with the clean frame
        one("fault.proxy.delay-within-timeout", Rule("delay", r" ok frame ", seconds=within), frame_within)
        one("fault.proxy.delay-past-timeout", Rule("delay", r" ok frame ", seconds=bound + 1.5), frame, expect=Timeout)
        one("fault.proxy.drop-terminal", Rule("drop", r" ok state "), state, expect=Timeout)
        # The other direction: a host write cut mid-command (a host that crashed or gave up
        # mid-write) leaves the device an unfinished line. The device is frozen, so the cut
        # line and whatever the recovery sends next reach it in one read, with no 500 ms gap
        # to make the cut line stale: only the resync's line end keeps the next command from
        # joining it and going unanswered.
        c = run.case("fault.input.cut-command")
        if run.wanted(c.id):
            cut_id = s.c.next_id
            s.c.next_id += 1
            s.dev.freeze()
            s.c.send(f"@tandem {cut_id} fra")
            timer = threading.Timer(0.5, s.dev.thaw)
            timer.start()
            try:
                recover_and_verify(c)
            except ProtocolFault as e:
                c.check(False, f"no recovery after a cut command: {type(e).__name__}: {e}")
            finally:
                timer.join()
            c.observe("fault", "cut-command")
            run.done(c)
        else:
            run.cases.remove(c)
        # A host write cut right after its id (a prefix of every verb, the bridge's `native`
        # included), then a pause past the device's 500 ms stale-line limit: the device drops
        # the cut line by itself, so the next command is answered with no resync.
        c = run.case("fault.input.stale-cut-command")
        if run.wanted(c.id):
            before = s.c.state()
            cut_id = s.c.next_id
            s.c.next_id += 1
            s.c.send(f"@tandem {cut_id} ")
            time.sleep(0.8)
            try:
                t0 = time.monotonic()
                after = s.c.state(timeout=bound + REPLY_HEADROOM_S)
                c.metric("call_s", time.monotonic() - t0)
                c.check(state_key(after) == state_key(before), f"the state changed: {after} vs {before}")
            except ProtocolFault as e:
                c.check(False, f"the command after a stale cut line went unanswered: {type(e).__name__}: {e}")
                s.c.resync(timeout=bound + REPLY_HEADROOM_S)
            c.observe("fault", "stale-cut-command")
            run.done(c)
        else:
            run.cases.remove(c)
        s.close()
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def fault_resets(run):
    """`reset` at awkward points, a reset the client didn't ask for, and process death; each
    followed by resync and a check of the resumed state against the reference."""
    def session_case(cid, body):
        if not run.wanted(cid):
            return
        s = run.session(cid.split(".", 1)[1])
        c = run.case(cid)
        try:
            s.on()
            resume_r1(s)
            s.act()
            body(s, c)
            s.compare(c, [k for k in s.looks])
            s.close()
            for boot, same, detail in s.save_checks:
                c.check(same, f"boot {boot}: saves differ from the reference: {detail}")
            run.done(c)
        except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
            abort(run, s, {}, e)

    def mid_reveal(s, c):
        # An action (it saves), then `reset` at once: the new scene is still being typed.
        s.do("key enter")
        s.do("text 1")
        saved = scene_number(s.c.state(), "after an action that saves", c)
        s.reset()
        resume_r1(s)
        look = s.look("resumed")
        c.observe("resumed_scene", look["state"]["scene"])
        c.check(look["state"]["scene"] == f"s{saved:03d}", f"resumed at {look['state']['scene']}, saved s{saved:03d}")

    def in_menu(s, c):
        before = s.c.state()
        s.play(["key esc", "sync"])
        c.check(s.c.state()["screen"] == "menu", "Esc didn't open the menu")
        s.reset()
        resume_r1(s)
        look = s.look("resumed")
        c.check((look["state"]["role"], look["state"]["scene"]) == (before["role"], before["scene"]),
                f"resumed {look['state']['role']}/{look['state']['scene']}, before {before['role']}/{before['scene']}")

    def at_role_list(s, c):
        before = s.c.state()
        s.leave_to_roles()
        s.reset()
        resume_r1(s)
        look = s.look("resumed")
        c.check(look["state"]["scene"] == before["scene"], f"resumed {look['state']['scene']}, before {before['scene']}")

    def twice(s, c):
        before = s.c.state()
        s.ask_reset()
        s.c.wait_for(r"\bev=boot\b.*\breset=sw\b", timeout=15)
        s.end_boot()
        s.reset()  # straight after the new boot's first line
        c.check(len(set(h["boot"] for h in s.hellos)) == 2 and len(set(s.c.boots_seen)) == 3,
                f"boots seen {s.c.boots_seen}")
        c.check(not s.c.unexpected_boots, f"unexpected boots {s.c.unexpected_boots}")
        resume_r1(s)
        look = s.look("resumed")
        c.check(look["state"]["scene"] == before["scene"], f"resumed {look['state']['scene']}, before {before['scene']}")

    def unexpected(s, c):
        c.unplanned_boots_ok = True   # the boot this case injects; it counts them itself
        before = s.c.state()
        s.outside_reset()  # someone else on the port
        bound = run.args.fault_timeout
        t0 = time.monotonic()
        try:
            # The device restarts 300 ms (virtual) after its reply; keep asking until the
            # client sees the new boot (a status line or a hello) or the bound passes.
            while time.monotonic() - t0 < bound + 5 and not s.c.unexpected_boots:
                try:
                    s.c.state(timeout=bound)
                except Timeout:
                    s.c.resync(timeout=bound + 5)
        except ProtocolFault as e:
            c.check(False, f"{type(e).__name__} while looking for the new boot: {e}")
        c.metric("detect_s", time.monotonic() - t0)
        c.check(len(s.c.unexpected_boots) == 1, f"unexpected boots seen: {s.c.unexpected_boots}")
        c.observe("verdict", "unexpected reset detected" if s.c.unexpected_boots else "missed")
        s.end_boot()
        hello = s.c.resync(timeout=10)
        c.check(hello["reset"] == "sw", f"the new boot says reset={hello['reset']}")
        resume_r1(s)
        look = s.look("resumed")
        c.check(look["state"]["scene"] == before["scene"], f"resumed {look['state']['scene']}, before {before['scene']}")

    def death_idle(s, c):
        before = s.c.state()
        s.dev.signal(signal.SIGKILL)
        expect_fault(c, LinkClosed, s.c.state, timeout=run.args.fault_timeout, bound_s=run.args.fault_timeout + 1)
        s.lost_power()
        s.on()
        resume_r1(s)
        look = s.look("resumed")
        c.check(state_key(look["state"]) == state_key(before), f"resumed {state_key(look['state'])} != {state_key(before)}")

    def death_mid_dump(s, c):
        # The kill must land while the device is still writing the dump. Running free, the
        # device can write the whole dump (about 29 KB, less than a pipe holds) before a
        # SIGKILL sent on seeing its first chunk arrives, if the host is loaded: the terminal
        # line then reaches the client, the kill having come too late to test anything. Such an
        # attempt is repeated on a new boot, at most three times in all; if no kill lands
        # mid-dump, the case is an error (nothing tested), never a pass.
        for attempt in range(1, 4):
            before = s.c.state()
            rid = s.c.next_id
            s.c.send(f"@tandem {rid} dump\n")
            s.c.next_id += 1
            s.c.wait_for(rf"\] test {rid} dump 0 ", timeout=10)  # the dump has started
            s.dev.signal(signal.SIGKILL)
            t0 = time.monotonic()
            try:
                s.c.wait_for(rf"\] test {rid} (ok|err) ", timeout=run.args.fault_timeout)
            except (LinkClosed, Timeout) as e:
                c.metric("detect_s", time.monotonic() - t0)
                c.observe("detected", e.kind)
                break
            s.lost_power()
            s.on()
            resume_r1(s)
        else:
            raise RuntimeError("each of 3 kills landed after the dump had completed: nothing was tested")
        if attempt > 1:
            c.metric("attempts", attempt)
        s.lost_power()
        s.on()
        resume_r1(s)
        look = s.look("resumed")
        c.check(state_key(look["state"]) == state_key(before), f"resumed {state_key(look['state'])} != {state_key(before)}")

    session_case("fault.reset-mid-reveal-after-save", mid_reveal)
    session_case("fault.reset-in-menu", in_menu)
    session_case("fault.reset-at-role-list", at_role_list)
    session_case("fault.reset-twice-quickly", twice)
    session_case("fault.unexpected-reset", unexpected)
    session_case("fault.process-death-idle", death_idle)
    session_case("fault.process-death-mid-dump", death_mid_dump)


def classify_saves(native, ref, written, carried=None):
    """After a boot: (torn paths, other differences). A save file differing from the reference
    is torn only if it is the slot the interrupted save was writing (it differs between the
    reference and `written`, the reference after one more action) and holds a strict prefix
    of that record, empty included. `carried`, {path: (native bytes, reference bytes)}, holds
    slots torn in an earlier boot: one that no save has rewritten since (the same bytes on
    both sides, as resuming doesn't save) is that same tear, neither a new one nor a
    difference. Anything else is a difference."""
    carried = carried or {}
    torn, other = [], []
    for path in sorted(set(native) | set(ref)):
        a, b = native.get(path), ref.get(path)
        if a == b or carried.get(path) == (a, b):
            continue
        n = written.get(path)
        if a is not None and n is not None and n != b and len(a) < len(n) and n.startswith(a):
            torn.append(path)
        else:
            other.append(f"{path}: {None if a is None else len(a)} B vs {None if b is None else len(b)} B")
    return torn, other


def fault_random_kills(run, cid, kills):
    """Seeded random SIGKILLs while actions stream in; after each, a fresh power-on must
    resume at the last acknowledged action's scene or the one after it (an action whose
    save completed before its reply), never at nothing or an error. Only the suite's own
    SIGKILL may end a boot: a link that fails before it, or any other exit, fails the case."""
    s = run.session(cid.split(".", 1)[1])
    c = run.case(cid)
    rng = random.Random(run.seed_for(cid))
    try:
        s.on()
        resume_r1(s)
        # One acknowledged save before any kill. Kills that tear the session's first saves leave
        # no good record, and the documented "could not be read" notice and fresh start follow
        # (fault.power-cut-first-save covers that); with a good record on the card, every tear
        # must leave one to resume from.
        s.play(["key enter", "text 1", "sync"])
        outcomes = {}
        written = {}  # twin boot -> the reference's saves after one more action
        last_scene = scene_number(s.c.state(), "after the first acknowledged save", c)
        for k in range(kills):
            n_actions = rng.randint(1, 3)
            acked = last_scene
            # 0: the device may not have read the action yet; a few ms: it may be mid-action.
            delay = rng.choice([0.0, rng.uniform(0.0, 0.002), rng.uniform(0.0, 0.02)])
            sent = 0
            early = None
            for a in range(n_actions):
                try:
                    if a == n_actions - 1:
                        rid = s.c.next_id
                        s.c.send(f"@tandem {rid} key enter\n@tandem {rid + 1} text 1\n")
                        s.c.next_id += 2
                        time.sleep(delay)
                        s.dev.signal(signal.SIGKILL)
                        sent = 1
                    else:
                        s.c.cmd("key enter", timeout=5)
                        s.c.cmd("text 1", timeout=5)
                        s.c.cmd("sync 20000", timeout=10)
                        acked += 1
                except ProtocolFault as e:
                    early = f"{type(e).__name__}: {e}"
                    break
            code = s.dev.power_off("unplug")
            c.check(early is None, f"kill {k}: the link failed before the suite's kill ({early})")
            c.check(code == -signal.SIGKILL, f"kill {k}: the device ended with exit {code}, not the suite's SIGKILL")
            # The twin learns how many actions completed only from the resumed scene.
            s.on()
            s.c.cmd("text 1", timeout=5)
            s.c.cmd("sync 20000", timeout=30)
            s.c.cmd("text 1", timeout=5)
            s.c.cmd("sync 20000", timeout=30)
            st = s.c.state()
            got = int(st["scene"][1:]) if st["scene"].startswith("s") else -1
            ok = st["screen"] == "scene" and st["role"] == "r1" and acked <= got <= acked + sent
            c.check(ok, f"kill {k}: resumed {st['screen']}/{st['role']}/{st['scene']}, acknowledged s{acked:03d}")
            outcome = "newest" if got == acked + sent and sent else "acknowledged"
            outcomes[outcome] = outcomes.get(outcome, 0) + 1
            for _ in range(max(got - last_scene, 0)):
                for cmd in ("key enter", "text 1", "sync"):
                    s.twin.keys(cmd)
            nxt = s.twin.what_if(["key enter", "text 1", "sync"])
            s.end_boot()
            written[s.twin.boot] = nxt
            for cmd in ("text 1", "sync", "text 1", "sync"):
                s.twin.keys(cmd)
            last_scene = max(got, last_scene)
            if got >= fixture.scene_count("r1") - 3 or not ok:
                break
        s.look("final", dump=False)
        s.compare(c, ["final"], observe=False)  # where it ends depends on the kills' timing
        c.metric("kills", sum(outcomes.values()))
        for k, v in outcomes.items():
            c.metric(f"resumed_{k}", v)
        s.close()
        # A kill between a save's truncating open and its last write leaves that slot a strict
        # prefix of the record being written (empty, natively): a torn write, which the resume
        # must survive. Any other difference from the reference fails.
        torn, other, carried = 0, [], {}
        for boot, native, ref in s.save_trees:
            t, o = classify_saves(native, ref, written.get(boot, {}), carried)
            torn += len(t)
            other += [f"boot {boot} {x}" for x in o]
            # The last kill's tear outlives its boot: the session's closing boot resumes (no
            # save) and has no record being written, but still holds the same torn slot.
            carried = {p: v for p, v in carried.items() if (native.get(p), ref.get(p)) == v}
            carried.update({p: (native.get(p), ref.get(p)) for p in t})
        c.metric("torn_slots_seen", torn)
        c.check(not other, "save files differ from the reference beyond a torn write: " + "; ".join(other[:4]))
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


# --- endurance -----------------------------------------------------------------------------

def endurance_switches(run, cid, switches, look_every):
    s = run.session(cid.split(".", 1)[1])
    c = run.case(cid)
    try:
        s.on()
        before, loaded = roles_then_r1(s)
        s.act()
        points = switch_loop(s, c, switches, label="sw", look_every=look_every, baseline=before, first_load=loaded)
        c.metric("role_loads", points["loads"])
        c.check(points["loads"] == switches + 1, f"{points['loads']} role loads seen, expected {switches + 1}")
        s.compare(c, points["labels"])
        c.metric("loop_wall_s", points["wall_s"])
        run.done(c)
        alloc_case(run, "alloc.flat-" + cid.rsplit(".", 1)[1], points, warmup=1)
        if run.backend == "d2":
            freed_case(run, "d2.package-freed-on-leave-" + cid.rsplit(".", 1)[1], points, package_bytes(run))
        s.close()
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def endurance_fullsize(run, cid, adv, switches, look_every):
    """Role switches on a full-size adventure (--backend d2: the largest packages, fullsize_32k's
    r1 within 96 B of the 32 KiB limit): `switches` loads alternating r2 and r1 from fresh
    roles, each checked as switch_loop does; looks compared with the reference; live memory at
    the role list flat (alloc.flat-*), every load holding its package whole, and every leave
    freeing it."""
    s = run.session(cid.split(".", 1)[1], variant="fullsize")
    c = run.case(cid)
    tag = cid.split(".", 1)[1]
    try:
        s.on()
        s.play([f"text {FULLSIZE_ENTRY[adv]}", "sync"])
        c.check(is_role_list(s.c.state()), "the adventure didn't open on its role list")
        before = native_live(s)
        s.play(["text 1", "sync"])
        st = s.c.state()
        c.check(st["screen"] == "scene" and st["role"] == "r1", f"r1 didn't load: {st['screen']}/{st['role']}")
        points = switch_loop(s, c, switches, label="fs", look_every=look_every, baseline=before, first_load=True)
        c.metric("role_loads", points["loads"])
        c.check(points["loads"] == switches + 1, f"{points['loads']} role loads seen, expected {switches + 1}")
        s.compare(c, points["labels"])
        c.metric("loop_wall_s", points["wall_s"])
        run.done(c)
        sizes = {x["role"]: x["packageBytes"] for x in run.provenance["fullsize_compile"][adv]["roles"]}
        alloc_case(run, f"alloc.flat-{tag}", points, warmup=1)
        residency_case(run, f"d2.package-held-whole-{tag.split('-switches')[0]}", points, sizes)
        freed_case(run, f"d2.package-freed-on-leave-{tag.split('-switches')[0]}", points, sizes)
        s.close()
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def endurance_to_ending(run, cid, cycle_every, reset_every):
    """Both fixture roles played to their endings, one save per scene, with a power cycle
    every `cycle_every` actions and a `reset` every `reset_every`; every resume is checked
    against the reference, and the save files after every boot."""
    s = run.session(cid.split(".", 1)[1])
    c = run.case(cid)
    try:
        s.on()
        resumes = 0
        s.navigate(1, 1)
        for role_key, role in ((1, "r1"), (2, "r2")):
            if role_key == 2:
                s.play(["text 2", "sync"])  # from the role list r1's ending left us on
            n = fixture.scene_count(role)
            for i in range(1, n):
                s.act()
                if i % cycle_every == 0 or i % reset_every == 0:
                    before = s.c.state()
                    if i % cycle_every == 0:
                        s.cycle("unplug")
                    else:
                        s.reset()
                    s.navigate(1, role_key)
                    after = s.c.state()
                    resumes += 1
                    c.check(state_key(after) == state_key(before), f"{role} action {i}: resumed {state_key(after)}"
                                                                    f" != {state_key(before)}")
                    lab = f"{role}.resume-{i:03d}"
                    s.look(lab, dump=False)
            end = s.look(f"{role}.ending")
            c.check(end["state"]["screen"] == "ending", f"{role}: ended on {end['state']['screen']}")
            s.leave_to_roles()
        s.compare(c, list(s.looks))
        c.metric("resumes", resumes)
        s.close()
        for boot, same, detail in s.save_checks:
            c.check(same, f"boot {boot}: saves differ from the reference: {detail}")
        c.metric("boots", len(s.save_checks))
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def reference_case(run):
    c = run.case("reference.oracle-matches-headless")
    checks = [x for s in run.sessions for x in s.twin.crosschecks]
    # The references' own reader, as every oracle run and tandem-headless reported it, in the
    # sessions meant for the suite's backend (the D2 controls run the other build on purpose).
    readers = set().union(*[s.twin.readers for s in run.sessions if s.expect == run.backend] or [set()])
    want = {"compiled", "headless-compiled"} if run.backend == "d2" else {"toml", "headless-toml"}
    c.observe("backend", run.backend if readers == want else "mixed" if readers else "none")
    c.observe("backend_detail", f"reference readers {sorted(readers)}")
    if run.oracle is None:
        return run.done(c, "error", "no --oracle: frames and screen text were not compared")
    c.metric("crosschecks", len(checks))
    c.metric("crosschecks_skipped", sum(s.twin.crosschecks_skipped for s in run.sessions))
    for what, ok, detail in checks:
        c.check(ok, f"{what}: {detail}")
    c.check(len(checks) > 0, "no boot was cross-checked")
    return run.done(c)


# --- the full-size fixtures -----------------------------------------------------------------

FULLSIZE_ENTRY = {adv: n + 1 for n, adv in enumerate(sorted(fixture.FULLSIZE))}  # library entries


def fullsize_plays(adv, role, backend_name):
    """Whether a build plays the role: the compiled build plays every one; the TOML build only
    roles within the TOML path's limit."""
    return backend_name == "d2" or fixture.FULLSIZE[adv]["roles"][role]["toml"] <= fixture.TOML_LIMIT


def fullsize_fixture_case(run):
    """The full-size fixtures as generated and compiled: their shape, sizes within their bands,
    the same bytes when generated again, and every role's walkthrough passing in
    tandem-headless, from the TOML and from the staged packages alike (packages alone for a role
    over the TOML limit)."""
    c = run.case("fullsize.fixture")
    reports = run.provenance["fullsize_compile"]
    toml_root = run.contents.get("fullsize-toml", run.contents["fullsize"])
    d2_root = os.path.join(run.out, "content", "fullsize-d2")
    for adv, roles in sorted(run.fullsize.items()):
        spec = fixture.FULLSIZE[adv]
        c.check(fixture.fullsize(adv)["files"] == fixture.fullsize(adv)["files"], f"{adv}: generated twice, differs")
        pk = {r["role"]: r for r in reports[adv]["roles"]}
        c.observe(f"{adv}.adventure.sha256", reports[adv]["adventureSha256"])
        for role, r in sorted(roles.items()):
            key = f"{adv}.{role}"
            for m in ("scenes", "items", "flags", "actions", "show_if", "prompts", "toml_bytes", "walk_steps"):
                c.metric(f"{key}.{m}", r[m])
            c.metric(f"{key}.walk_saves", len(r["saves"]))
            c.metric(f"{key}.package_bytes", pk[role]["packageBytes"])
            c.observe(f"{key}.toml.sha256", pk[role]["sourceSha256"])
            c.observe(f"{key}.package.sha256", pk[role]["packageSha256"])
            c.check((pk[role]["scenes"], pk[role]["items"]) == (r["scenes"], r["items"]),
                    f"{key}: compile counted {pk[role]['scenes']} scenes, {pk[role]['items']} items")
            lo, hi = spec["roles"][role]["package"]
            c.check(lo <= pk[role]["packageBytes"] <= hi,
                    f"{key}: package {pk[role]['packageBytes']} B, outside {lo}..{hi}")
            c.check(pk[role]["packageBytes"] <= fixture.PACKAGE_LIMIT, f"{key}: over the package limit")
        r = subprocess.run([run.headless, "walkthrough", "--content", toml_root, "--adventure", adv, "--compiled",
                            "--packages", d2_root], capture_output=True, text=True, timeout=600)
        try:
            w = json.loads(r.stdout)
        except ValueError:
            w = {}
        c.check(r.returncode == 0 and w.get("ok") is True, f"{adv}: tandem-headless walkthrough exit {r.returncode}: "
                                                           f"{r.stderr.strip()[-300:]}")
        for wr in w.get("roles", []):
            key = f"{adv}.{wr['role']}"
            comp = wr.get("compiled", {})
            only = not fullsize_plays(adv, wr["role"], "toml")
            c.check(wr.get("passed") is True and comp.get("passed") is True, f"{key}: walkthrough {wr.get('message')}"
                                                                              f" {comp.get('message')}")
            c.check(comp.get("packageOnly") is only, f"{key}: packageOnly {comp.get('packageOnly')}, expected {only}")
            c.check(comp.get("staged") == "same", f"{key}: the staged package isn't what the TOML compiles to")
            c.metric(f"{key}.headless.saves_compared", comp.get("savesCompared", 0))
            c.metric(f"{key}.headless.resumes_compared", comp.get("resumesCompared", 0))
    if run.backend == "d2":
        root = run.contents["fullsize"]
        toml = [f for d in os.listdir(root) for f in os.listdir(os.path.join(root, d))
                if f.endswith(".toml") and f != "adventure.toml"]
        c.check(not toml, f"the compiled full-size card holds role TOML: {toml[:3]}")
        c.observe("backend", "d2" if not c.failures else "mixed")
        c.observe("backend_detail", "compiled-only cards staged by tandem-headless compile")
    else:
        c.observe("backend", "toml")
        c.observe("backend_detail", "TOML cards")
    for variant in sorted(v for v in run.contents if v.startswith("fullsize")):
        c.observe(f"fixture.{variant}", backend.tree_digest(run.contents[variant]))
    return run.done(c)


def model_state(point):
    return (point["scene"], tuple(point["flags"]), tuple(point["items"]))


def native_model_state(st):
    return (st["scene"], tuple(st["flags"]), tuple(st["items"]))


def save_point(points, fraction, with_items=True):
    """The index of the first save point at or after `fraction` of the walkthrough whose state
    holds items (if any does)."""
    start = int(len(points) * fraction)
    for i in range(start, len(points)):
        if points[i]["save"] and (points[i]["items"] or not with_items):
            return i
    for i in range(start, len(points)):
        if points[i]["save"]:
            return i
    raise ValueError("no save point")


def fullsize_drive(s, c, adv, role, segments, measure=False):
    """Plays a full-size role's walkthrough from a fresh boot: library -> adventure -> role,
    then the generated commands in `segments` [(label, start point, end point, how)], how
    "look" (a look at the end point, its state checked against the model) or "cycle" (an unplug
    there, then back to the role: the look `label` must show the state the model saved).
    Returns the labels looked at. With measure, records the load's live-memory step."""
    r = run_summary(s.run, adv, role)
    cmds, points = r["commands"], r["points"]
    s.play([f"text {FULLSIZE_ENTRY[adv]}", "sync"])
    if measure:
        n0, b0 = native_live(s)
    s.play([f"text {1 + sorted(fixture.FULLSIZE[adv]['roles']).index(role)}", "sync"])
    if measure:
        n1, b1 = native_live(s)
        c.metric("load.blocks", n1 - n0)
        c.metric("load.bytes", b1 - b0)
    labels = []
    at = 0
    step = 0
    for label, end, how in segments:
        upto = points[end]["cmd"] if end is not None else len(cmds)
        # Step by step, the engine's state after each against the model's (`state` is an
        # observation: the references don't see it).
        while step < len(points) and points[step]["cmd"] <= upto:
            pt = points[step]
            s.play(cmds[at:pt["cmd"]])
            at = pt["cmd"]
            st = s.c.state()
            want_screen = "ending" if step == len(points) - 1 else pt["screen"]
            got = (st["screen"], st["scene"], tuple(st["flags"]), tuple(st["items"]))
            if got != (want_screen,) + model_state(pt) and not c.failures:
                c.check(False, f"step {step}: the engine is at {got}, the model at {(want_screen,) + model_state(pt)}")
            step += 1
        c.metric("steps_checked", step)
        want = model_state(points[end]) if end is not None else (r["end"]["scene"], tuple(r["end"]["flags"]),
                                                                    tuple(r["end"]["items"]))
        if how == "cycle":
            s.cycle("unplug")
            s.play([f"text {FULLSIZE_ENTRY[adv]}", "sync",
                    f"text {1 + sorted(fixture.FULLSIZE[adv]['roles']).index(role)}", "sync"])
        look = s.look(label)
        st = look["state"]
        c.check(native_model_state(st) == want,
                f"{label}: {st['screen']}/{st['scene']} flags {st['flags']} items {st['items']}, the model has "
                f"{want[0]} flags {list(want[1])} items {list(want[2])}")
        expect_screen = "ending" if end is None else "scene"
        c.check(st["screen"] == expect_screen, f"{label}: screen {st['screen']}, expected {expect_screen}")
        labels.append(label)
    return labels


def run_summary(run, adv, role):
    return run.fullsize[adv][role]


def fullsize_walk(run, cid, adv, role):
    """A full-size role's whole walkthrough on the suite's build: looks at a third, at a save
    past half (then an unplug and back to the role, which must resume there), and at the
    ending; every look equals the reference reading the same form, every boot's saves too,
    and every state equals the generator's model. In d2 the load's live-memory step must be the
    package's bytes in a few blocks."""
    s = run.session(cid.split(".", 1)[1], variant="fullsize")
    c = run.case(cid)
    try:
        r = run_summary(run, adv, role)
        pts = r["points"]
        third, cut = save_point(pts, 1 / 3, with_items=False), save_point(pts, 1 / 2)
        s.on()
        labels = fullsize_drive(s, c, adv, role, [("third", third, "look"), ("before-cut", cut, "look"),
                                                  ("resumed", cut, "cycle"), ("end", None, "look")], measure=True)
        s.compare(c, labels, pngs=["end"])
        s.close()
        for boot, same, detail in s.save_checks:
            c.check(same, f"boot {boot}: saves differ from the reference: {detail}")
        c.metric("commands", len(r["commands"]))
        c.metric("steps", len(pts))
        c.metric("boots", len(s.hellos))
        if run.backend == "d2":
            pkg = {x["role"]: x["packageBytes"] for x in run.provenance["fullsize_compile"][adv]["roles"]}[role]
            db, dn = c.metrics.get("load.bytes", 0), c.metrics.get("load.blocks", 0)
            c.check(pkg <= db <= pkg + 1024 and dn <= 8,
                    f"loading the role added {dn} blocks, {db} B for a {pkg} B package (one package block expected)")
        run.fullsize_sessions[(adv, role)] = s
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError, ValueError) as e:
        abort(run, s, {}, e)


def fullsize_refused(run, cid, adv, role):
    """The TOML build on a role over the TOML path's limit: the engine's error screen names the
    role's file and its size; Enter stops there again; nothing is written."""
    s = run.session(cid.split(".", 1)[1], variant="fullsize")
    c = run.case(cid)
    try:
        s.on()
        s.play([f"text {FULLSIZE_ENTRY[adv]}", "sync",
                f"text {1 + sorted(fixture.FULLSIZE[adv]['roles']).index(role)}", "sync"])
        st = s.look("refused")["state"]
        err = st.get("error") or ""
        c.observe("error", err)
        c.check(st["screen"] == "error" and err.startswith(f"{adv}/{role}.toml: "), f"choosing the role reached "
                f"{st['screen']}/{st['scene']}: {err!r}")
        s.play(["key enter", "sync"])
        c.check(s.look("retried")["state"]["screen"] == "error", "Enter on an unchanged card left the error screen")
        s.compare(c, ["refused", "retried"], pngs=["refused"])
        s.close()
        c.check(not s.card_saves(), f"the refused card holds saves {sorted(s.card_saves())}")
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def fullsize_groups(backend_name):
    groups = [("fullsize-fixture", fullsize_fixture_case, ["fullsize.fixture"], False)]
    for adv in sorted(fixture.FULLSIZE):
        short = adv.split("_", 1)[1]
        for role in sorted(fixture.FULLSIZE[adv]["roles"]):
            if fullsize_plays(adv, role, backend_name):
                cid = f"fullsize.{short}.{role}-walkthrough"
                groups.append((f"fs-{short}-{role}", lambda r, cid=cid, adv=adv, role=role: fullsize_walk(r, cid, adv, role),
                               [cid], False))
            elif role == "r1":
                cid = f"fullsize.{short}.{role}-refused-by-toml-build"
                groups.append((f"fs-{short}-{role}-refused",
                               lambda r, cid=cid, adv=adv, role=role: fullsize_refused(r, cid, adv, role), [cid], False))
    return groups


# --- parity and save compatibility between the builds (--backend d2) ------------------------

def other_backend(run):
    return "toml" if run.backend == "d2" else "d2"


def other_variant(run):
    """The full-size card the other build reads."""
    return "fullsize-toml" if run.backend == "d2" else "fullsize"


def look_key(look):
    st = look["state"]
    return (look["frame"]["hash"], look["screen"]["hash"], st["screen"], st["role"], st["scene"],
            tuple(st["flags"]), tuple(st["items"]))


def d2_parity(run, cid, adv):
    """Both builds, the same content: the other build (--control-native, on its own card) plays
    each role's whole walkthrough as the suite's build did in fullsize.*-walkthrough, with the
    same looks and the same unplug. Each equals its own reference (reading its own form), and
    the two builds equal each other at every look (frame, screen text, state) and in every
    boot's save files, byte for byte."""
    c = run.case(cid, expect=other_backend(run))
    if run.control_native is None:
        return run.done(c, "error", "no --control-native: the comparison needs the other build")
    short = adv.split("_", 1)[1]
    compared = 0
    c.sessions = []
    for role in sorted(fixture.FULLSIZE[adv]["roles"]):
        mine = run.fullsize_sessions.get((adv, role))
        if mine is None:
            c.check(False, f"{role}: fullsize.{short}.{role}-walkthrough didn't finish: nothing to compare with")
            continue
        s = run.session(f"parity-{short}-{role}", variant=other_variant(run), binary=run.control_native,
                        compiled=other_backend(run) == "d2", expect=other_backend(run))
        c.sessions.append(s)
        r = run_summary(run, adv, role)
        pts = r["points"]
        third, cut = save_point(pts, 1 / 3, with_items=False), save_point(pts, 1 / 2)
        s.on()
        labels = fullsize_drive(s, c, adv, role, [("third", third, "look"), ("before-cut", cut, "look"),
                                                  ("resumed", cut, "cycle"), ("end", None, "look")])
        s.compare(c, labels, observe=False)
        s.close()
        for label in labels:
            a, b = look_key(mine.looks[label]), look_key(s.looks[label])
            c.check(a == b, f"{role} {label}: {run.backend} {a[:5]} != {other_backend(run)} {b[:5]}")
            compared += 1
        for boot, same, detail in s.save_checks:
            c.check(same, f"{role} boot {boot}: the other build's saves differ from its reference: {detail}")
        mine_trees = [t for _, t, _ in mine.save_trees]
        other_trees = [t for _, t, _ in s.save_trees]
        c.check(len(mine_trees) == len(other_trees) and all(x == y for x, y in zip(mine_trees, other_trees)),
                f"{role}: the two builds' save files differ (boots {len(mine_trees)} and {len(other_trees)})")
        c.metric(f"{role}.save_files", len(other_trees[-1]) if other_trees else 0)
    c.metric("looks_compared", compared)
    run.done(c)


def d2_save_chain(run, cid, adv, role, builds, cuts):
    """Progress handed between the builds mid-game, hop by hop. builds[0] plays the role from a
    fresh start to the save at cuts[0] (a fraction of the walkthrough: the first save point there
    holding items) on its own card. Each next build's card gets the save files the previous hop
    left; it must resume exactly there (scene, flags and items as the model saved them; at the
    walkthrough's own resume point, the same screen as fullsize.<size>.<role>-walkthrough
    resumed to) without writing anything, then play on to the next cut. The last hop plays to the
    ending, which must equal the walkthrough's: the model's end state, the same screen and the
    same save files, byte for byte. Every look and every boot's saves equal the hop's reference
    (reading its own build's form, its twin starting from the same saves)."""
    c = run.case(cid, expect=join_backends(builds))
    if run.control_native is None:
        return run.done(c, "error", "no --control-native: the hand-over needs both builds")
    forms = {run.backend: (run.native, "fullsize"), other_backend(run): (run.control_native, other_variant(run))}
    r = run_summary(run, adv, role)
    pts = r["points"]
    at = [save_point(pts, f) for f in cuts]
    for i in at:
        c.check(pts[i]["items"] and len(pts[i]["flags"]) >= 3, f"a hand-over point holds {pts[i]}")
    c.check(len({model_state(pts[i]) for i in at}) == len(at), "two hand-over points hold the same state")
    own = run.fullsize_sessions.get((adv, role))
    if own is None or "resumed" not in own.looks:
        return run.done(c, "error", f"fullsize.{adv.split('_', 1)[1]}.{role}-walkthrough didn't finish")
    walk_cut = save_point(pts, 1 / 2)   # where fullsize_walk resumed from its own saves
    role_no = 1 + sorted(fixture.FULLSIZE[adv]["roles"]).index(role)
    c.sessions, saves = [], None
    for n, build in enumerate(builds):
        hop = f"hop{n + 1}"
        s = run.session(f"{cid.rsplit('.', 1)[1]}-{hop}-{build}", variant=forms[build][1], binary=forms[build][0],
                        compiled=build == "d2", expect=build)
        c.sessions.append(s)
        labels, start = [], 0
        if saves is not None:
            s.seed_saves(saves)
        s.on()
        s.play([f"text {FULLSIZE_ENTRY[adv]}", "sync", f"text {role_no}", "sync"])
        if saves is not None:
            prev = at[n - 1]
            look = s.look(f"{hop}-resumed")
            labels.append(f"{hop}-resumed")
            c.check(look["state"]["screen"] == "scene" and native_model_state(look["state"]) == model_state(pts[prev]),
                    f"{hop} ({build}) resumed at {look['state']}, the save holds {model_state(pts[prev])}")
            c.check(s.card_saves() == saves, f"{hop} ({build}): resuming wrote to the save files")
            if prev == walk_cut:   # whoever wrote the saves, the same screen as the walkthrough's resume
                c.check(look_key(look) == look_key(own.looks["resumed"]),
                        f"{hop} ({build}): the screen resumed differs from the walkthrough's at the same save")
            start = pts[prev]["cmd"]
        if n < len(at):
            s.play(r["commands"][start:pts[at[n]]["cmd"]])
            look = s.look(f"{hop}-written")
            labels.append(f"{hop}-written")
            c.check(native_model_state(look["state"]) == model_state(pts[at[n]]),
                    f"{hop} ({build}) stopped at {look['state']}, the model at {model_state(pts[at[n]])}")
        else:
            s.play(r["commands"][start:])
            look = s.look(f"{hop}-end")
            labels.append(f"{hop}-end")
            c.check(look["state"]["screen"] == "ending" and native_model_state(look["state"]) ==
                    (r["end"]["scene"], tuple(r["end"]["flags"]), tuple(r["end"]["items"])), f"{hop} ended at {look['state']}")
            c.check(look_key(look) == look_key(own.looks["end"]), f"{hop}: the ending's screen differs from the walkthrough's")
            c.check(s.card_saves() == own.save_trees[-1][1], f"{hop}: the save files at the ending differ from the "
                                                              "walkthrough's")
        s.compare(c, labels, pngs=[x for x in labels if x.endswith("-resumed")])
        s.close()
        for boot, same, detail in s.save_checks:
            c.check(same, f"{hop} ({build}) boot {boot}: saves differ from its reference: {detail}")
        saves = s.card_saves()
        c.metric(f"{hop}.save_files", len(saves))
        c.metric(f"{hop}.save_bytes", sum(len(v) for v in saves.values()))
    run.done(c)


def d2_compat_groups():
    adv = "fullsize_24k"
    return [
        ("parity-24k", lambda r: d2_parity(r, "d2.parity.fullsize-24k", adv), ["d2.parity.fullsize-24k"], False),
        ("handover-toml-to-d2", lambda r: d2_save_chain(r, "d2.saves.toml-written-d2-resumes", adv, "r1",
                                                        ["toml", "d2"], [1 / 2]),
         ["d2.saves.toml-written-d2-resumes"], False),
        ("handover-d2-to-toml", lambda r: d2_save_chain(r, "d2.saves.d2-written-toml-resumes", adv, "r1",
                                                        ["d2", "toml"], [1 / 2]),
         ["d2.saves.d2-written-toml-resumes"], False),
        # TOML -> D2 -> TOML: the D2 build resumes the TOML build's save, plays on to a later save
        # with more items and flags, and the TOML build resumes that and plays to the ending.
        ("round-trip", lambda r: d2_save_chain(r, "d2.saves.round-trip-toml-d2-toml", adv, "r1",
                                               ["toml", "d2", "toml"], [1 / 2, 3 / 4]),
         ["d2.saves.round-trip-toml-d2-toml"], False),
    ]


# --- package faults and storage recovery -----------------------------------------------------
#
# Each starts from the save fullsize.24k.r1-walkthrough made past half (its first boot's save
# files, items and flags held), on a fresh card, so a fault meets progress worth keeping.

FAULT_ADV, FAULT_ROLE = "fullsize_24k", "r1"


def cut_progress(run):
    """(save files, walkthrough session, cut index) of fullsize.24k.r1-walkthrough's first boot.
    Raises RuntimeError if that case didn't finish."""
    own = run.fullsize_sessions.get((FAULT_ADV, FAULT_ROLE))
    if own is None or not own.save_trees or "resumed" not in own.looks:
        raise RuntimeError("fullsize.24k.r1-walkthrough didn't finish: no progress to start from")
    pts = run_summary(run, FAULT_ADV, FAULT_ROLE)["points"]
    return own.save_trees[0][1], own, save_point(pts, 1 / 2)


def flip_byte(path, at, value=None):
    with open(path, "rb") as f:
        data = bytearray(f.read())
    data[at] = (data[at] ^ 0x01) if value is None else value
    with open(path, "wb") as f:
        f.write(bytes(data))


def package_layout(path):
    """(file bytes, global block offset, global block bytes) from a package's header."""
    with open(path, "rb") as f:
        data = f.read()
    return len(data), int.from_bytes(data[20:24], "little"), int.from_bytes(data[24:28], "little")


def fault_truncated(folder):
    path = os.path.join(folder, f"{FAULT_ROLE}.tpk")
    size = os.path.getsize(path)
    with open(path, "r+b") as f:
        f.truncate(size // 2)


def fault_header_byte(folder):
    flip_byte(os.path.join(folder, f"{FAULT_ROLE}.tpk"), 50)   # reserved, under the header's CRC


def fault_index_byte(folder):
    path = os.path.join(folder, f"{FAULT_ROLE}.tpk")
    _, at, size = package_layout(path)
    flip_byte(path, at + size // 2)


def fault_scene_byte(folder):
    path = os.path.join(folder, f"{FAULT_ROLE}.tpk")
    n, at, size = package_layout(path)
    flip_byte(path, (at + size + n) // 2)   # the middle of the scene chunks, after the index


def fault_missing(folder):
    os.remove(os.path.join(folder, f"{FAULT_ROLE}.tpk"))


def fault_newer_format(folder):
    flip_byte(os.path.join(folder, f"{FAULT_ROLE}.tpk"), 10, 0x7f)   # oldest reader: far ahead


def fault_older_format(folder):
    flip_byte(os.path.join(folder, f"{FAULT_ROLE}.tpk"), 8, 1)   # container version 1


def fault_other_role(folder):
    shutil.copyfile(os.path.join(folder, "r2.tpk"), os.path.join(folder, f"{FAULT_ROLE}.tpk"))


def fault_other_start(folder):
    path = os.path.join(folder, "adventure.toml")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    old = f'start = "chamber_00"\nfile = "{FAULT_ROLE}.toml"'
    if text.count(old) != 1:
        raise RuntimeError("adventure.toml: the role's start line isn't where the fixture writes it")
    with open(path, "w", encoding="utf-8") as f:
        f.write(text.replace(old, f'start = "chamber_01"\nfile = "{FAULT_ROLE}.toml"'))


# (case id suffix, fault, what the error screen says after "<adventure>/r1.tpk: ")
PACKAGE_FAULTS = [
    ("truncated", fault_truncated, "the package is cut short"),
    ("header-byte-changed", fault_header_byte, "the package header is damaged"),
    ("index-byte-changed", fault_index_byte, "the package index is damaged"),
    ("scene-byte-changed", fault_scene_byte, "a scene in the package is damaged"),
    ("missing", fault_missing, "the package is missing"),
    ("newer-format", fault_newer_format, "the package needs a newer engine"),
    ("older-format", fault_older_format, "the package was made for an older engine: compile it again"),
    ("other-role", fault_other_role, "the package is for another adventure or role: compile it again"),
    ("other-start-scene", fault_other_start, "the package is for another adventure or role: compile it again"),
]


def variant_from(run, name, base, change, adventure=FAULT_ADV):
    """A content variant: a copy of `base`'s root with `change(adventure folder)` applied."""
    root = os.path.join(run.out, "content", name)
    shutil.copytree(run.contents[base], root)
    change(os.path.join(root, adventure))
    run.contents[name] = root
    return root


def swap_card_folder(s, good_root):
    """As a player fixes a card: out it comes, the adventure's folder is put right from
    `good_root`, and it goes back in (a stale mount until the firmware mounts it again)."""
    s.c.native("card-out")
    folder = os.path.join(s.card, "tandem", "adventures", FAULT_ADV)
    shutil.rmtree(folder)
    shutil.copytree(os.path.join(good_root, FAULT_ADV), folder)
    if s.c.native("card-in")["card"] != "in":
        raise RuntimeError("the card isn't back in")


def resumed_as_walkthrough(c, look, own, pts, cut, label):
    """The look is the walkthrough's own resume at the cut: state as the model saved it, the
    same frame and screen as fullsize.24k.r1-walkthrough's `resumed` (which equals the
    reference)."""
    st = look["state"]
    c.check(st["screen"] == "scene" and native_model_state(st) == model_state(pts[cut]),
            f"{label}: at {st['screen']}/{native_model_state(st)}, the save holds {model_state(pts[cut])}")
    c.check(look_key(look) == look_key(own.looks["resumed"]),
            f"{label}: the screen differs from the walkthrough's resume at the same save")


def play_to_end_as_walkthrough(s, c, own, r, from_cmd):
    """Plays the rest of the walkthrough: the ending as the model has it, the same screen as
    the walkthrough's, and the same save files."""
    s.play(r["commands"][from_cmd:])
    end = s.look("end")
    st = end["state"]
    c.check(st["screen"] == "ending" and native_model_state(st) ==
            (r["end"]["scene"], tuple(r["end"]["flags"]), tuple(r["end"]["items"])), f"ended at {st}")
    c.check(look_key(end) == look_key(own.looks["end"]), "the ending's screen differs from the walkthrough's")
    c.check(s.card_saves() == own.save_trees[-1][1], "the save files at the ending differ from the walkthrough's")


def d2_package_fault(run, cid, fault, says):
    """A damaged or incompatible package where progress is saved: choosing the role stops on
    the error screen naming the package and what is wrong with it; Enter tries again and stops
    there again; the save files are untouched. The reference, reading the same card, shows
    the same screens. Then the card is fixed (out, the good package back, in) and Enter plays:
    the role resumes exactly at the save and plays on to the walkthrough's ending."""
    c = run.case(cid)
    try:
        saves, own, cut = cut_progress(run)
    except RuntimeError as e:
        return run.done(c, "error", str(e))
    r = run_summary(run, FAULT_ADV, FAULT_ROLE)
    pts = r["points"]
    variant = "pkgfault-" + cid.rsplit(".", 1)[1]
    variant_from(run, variant, "fullsize", fault)
    # tandem-headless --compiled compiles from the TOML beside a package: it can't read a
    # damaged one. The oracle reads the card's packages as the build does.
    s = run.session(cid.split(".", 1)[1], variant=variant, headless_check=False)
    c.session = s   # the case came first (it can end before a session exists)
    try:
        s.seed_saves(saves)
        s.on()
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync", "text 1", "sync"])
        st = s.look("refused")["state"]
        err = st.get("error") or ""
        c.observe("error", err)
        c.check(st["screen"] == "error" and err == f"{FAULT_ADV}/{FAULT_ROLE}.tpk: {says}",
                f"choosing the role reached {st['screen']}: {err!r}")
        c.check(s.card_saves() == saves, "the refused load changed the save files")
        s.play(["key enter", "sync"])
        st = s.look("retried")["state"]
        c.check(st["screen"] == "error" and st.get("error") == err, f"Enter on the same card reached {st['screen']}")
        s.compare(c, ["refused", "retried"], pngs=["refused"])
        # The references read one card for a whole boot: they can't follow the fix.
        s.twin.disabled = True
        swap_card_folder(s, run.contents["fullsize"])
        s.play(["key enter", "sync"])
        resumed_as_walkthrough(c, s.look("fixed"), own, pts, cut, "after the fix")
        c.check(s.card_saves() == saves, "resuming after the fix wrote to the save files")
        play_to_end_as_walkthrough(s, c, own, r, pts[cut]["cmd"])
        s.close()
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def edit_cut_title(folder, scene, toml=True):
    path = os.path.join(folder, f"{FAULT_ROLE}.toml")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    head = f"[scenes.{scene}]\ntitle = \"The "
    if text.count(head) != 1:
        raise RuntimeError(f"{FAULT_ROLE}.toml: no title line for {scene} where the fixture writes it")
    with open(path, "w", encoding="utf-8") as f:
        f.write(text.replace(head, head + "Other "))


def d2_package_other_version(run, cid):
    """A package compiled from another version of the content with the same ids (here the
    saved scene's title changed): by design it plays, the device checking only adventure, role
    and start. The role resumes at the save with the new title, as the reference reading the
    same package shows, and plays on to the ending."""
    c = run.case(cid)
    try:
        saves, own, cut = cut_progress(run)
    except RuntimeError as e:
        return run.done(c, "error", str(e))
    r = run_summary(run, FAULT_ADV, FAULT_ROLE)
    pts = r["points"]
    scene = pts[cut]["scene"]
    toml_root = os.path.join(run.out, "content", "other-version-toml")
    os.makedirs(toml_root)
    shutil.copytree(os.path.join(run.contents["fullsize-toml"], FAULT_ADV), os.path.join(toml_root, FAULT_ADV))
    edit_cut_title(os.path.join(toml_root, FAULT_ADV), scene)
    out = os.path.join(run.out, "content", "other-version")
    report = backend.compile_root(run.headless, toml_root, out)[FAULT_ADV]
    run.contents["other-version"] = out
    old = {x["role"]: x["packageSha256"] for x in run.provenance["fullsize_compile"][FAULT_ADV]["roles"]}
    new = {x["role"]: x["packageSha256"] for x in report["roles"]}
    c.check(new[FAULT_ROLE] != old[FAULT_ROLE] and new["r2"] == old["r2"],
            "the edit didn't change r1's package alone")
    s = run.session(cid.split(".", 1)[1], variant="other-version", headless_check=False)
    c.session = s
    try:
        s.seed_saves(saves)
        s.on()
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync", "text 1", "sync"])
        look = s.look("resumed")
        st = look["state"]
        c.check(st["screen"] == "scene" and native_model_state(st) == model_state(pts[cut]),
                f"resumed at {st['screen']}/{native_model_state(st)}, the save holds {model_state(pts[cut])}")
        c.check(any(row.startswith("The Other ") for row in look["rows"][:2]),
                f"the new title isn't on the screen: {look['rows'][:2]}")
        c.check(look_key(look)[0] != look_key(own.looks["resumed"])[0], "the screen is the old version's")
        c.check(s.card_saves() == saves, "resuming wrote to the save files")
        s.play(r["commands"][pts[cut]["cmd"]:])
        end = s.look("end")
        c.check(end["state"]["screen"] == "ending", f"ended at {end['state']}")
        s.compare(c, ["resumed", "end"], pngs=["resumed"])
        s.close()
        for boot, same, detail in s.save_checks:
            c.check(same, f"boot {boot}: saves differ from the reference: {detail}")
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def role_file(run):
    return f"{FAULT_ROLE}.tpk" if run.backend == "d2" else f"{FAULT_ROLE}.toml"


def storage_session(run, c, variant="fullsize"):
    """A session for case c on the full-size card holding the walkthrough's progress. The
    references can't model a card that comes and goes or fails a read or write: these cases
    compare with the walkthrough's own screens and the generator's model instead."""
    saves, own, cut = cut_progress(run)
    s = run.session(c.id.split(".", 1)[1], variant=variant, headless_check=False)
    c.session = s
    s.twin.disabled = True
    s.seed_saves(saves)
    return s, saves, own, cut


def footer_warns(rows):
    return any("Saving failed!" in row for row in rows)


def next_save(pts, after):
    return next(i for i in range(after + 1, len(pts)) if pts[i]["save"])


def storage_card_absent(run, cid):
    """No card at power-on: the no-card screen, which Enter leaves as it is; the card goes in
    and Enter lists the adventures; the role resumes exactly at its save, as in the walkthrough."""
    c = run.case(cid)
    try:
        s, saves, own, cut = storage_session(run, c)
    except RuntimeError as e:
        return run.done(c, "error", str(e))
    pts = run_summary(run, FAULT_ADV, FAULT_ROLE)["points"]
    try:
        s.on(once_args=["--no-card"])
        rows = s.c.screen()["rows"]
        c.observe("no_card_screen", rows[0] if rows else "")
        c.check(s.c.native()["card"] == "out" and rows[:1] == ["No SD card"], f"at power-on without a card: {rows[:2]}")
        frame = s.c.frame()  # the adapter's own screen is on the panel, not a game frame
        c.check(frame["panel"] == "adapter", f"the no-card screen's frame reports panel={frame['panel']}")
        s.play(["key enter", "sync"])
        c.check(s.c.screen()["rows"][:1] == ["No SD card"], "Enter without a card left the no-card screen")
        c.check(s.c.native("card-in")["card"] == "in", "the card isn't in")
        s.play(["key enter", "sync"])
        if not c.check(s.c.screen()["rows"][:1] != ["No SD card"], "Enter with the card in left the no-card screen"):
            s.close()
            return run.done(c)
        st = s.look("library")["state"]
        c.check(st["screen"] == "library", f"Enter with the card in reached {st['screen']}")
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync", "text 1", "sync"])
        resumed_as_walkthrough(c, s.look("resumed"), own, pts, cut, "after the card went in")
        c.check(s.card_saves() == saves, "the save files changed")
        s.close()
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def storage_card_pulled(run, cid):
    """The card pulled mid-game: the next move plays but can't be saved (the footer says so;
    the card's files are as they were); the card goes back in and the move after saves (the
    firmware mounts it again first); after an unplug the role resumes at that move's state."""
    c = run.case(cid)
    try:
        s, saves, own, cut = storage_session(run, c)
    except RuntimeError as e:
        return run.done(c, "error", str(e))
    r = run_summary(run, FAULT_ADV, FAULT_ROLE)
    pts = r["points"]
    first = next_save(pts, cut)
    second = next_save(pts, first)
    try:
        s.on()
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync", "text 1", "sync"])
        resumed_as_walkthrough(c, s.look("resumed"), own, pts, cut, "before the pull")
        c.check(s.c.native("card-out")["card"] == "out", "the card isn't out")
        s.play(r["commands"][pts[cut]["cmd"]:pts[first]["cmd"]])
        look = s.look("unsaved")
        c.check(native_model_state(look["state"]) == model_state(pts[first]),
                f"the move without a card reached {native_model_state(look['state'])}")
        c.check(footer_warns(look["rows"]), f"no warning that saving failed: {look['rows'][-1:]}")
        c.check(s.card_saves() == saves, "the save files changed while the card was out")
        c.check(s.c.native("card-in")["card"] == "in", "the card isn't back in")
        s.play(r["commands"][pts[first]["cmd"]:pts[second]["cmd"]])
        look = s.look("saved-again")
        c.check(native_model_state(look["state"]) == model_state(pts[second]) and not footer_warns(look["rows"]),
                f"the move after the card went back: {native_model_state(look['state'])}, rows {look['rows'][-1:]}")
        c.check(s.c.native()["card"] == "mounted", "the firmware didn't mount the card again")
        written = s.card_saves()
        c.check(written != saves, "nothing was saved after the card went back in")
        s.cycle()
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync", "text 1", "sync"])
        st = s.look("resumed-after")["state"]
        c.check(st["screen"] == "scene" and native_model_state(st) == model_state(pts[second]),
                f"after an unplug the role resumed at {native_model_state(st)}, not {model_state(pts[second])}")
        c.check(s.card_saves() == written, "resuming wrote to the save files")
        s.close()
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def storage_read_error(run, cid):
    """A read of the role's file fails mid-load (the card stays in): the error screen names
    the file; nothing is written; Enter loads it again and the role resumes at its save. The
    card holds both forms (each role's TOML with its package beside it): a build that turned to
    the other form when its own can't be read would play on instead of stopping."""
    c = run.case(cid)
    if "fullsize-mixed" not in run.contents:
        compiled = run.contents["fullsize"] if run.backend == "d2" else os.path.join(run.out, "content", "fullsize-d2")
        run.contents["fullsize-mixed"] = backend.mixed_root(run.fullsize_root, compiled,
                                                            os.path.join(run.out, "content", "fullsize-mixed"))
    try:
        s, saves, own, cut = storage_session(run, c, "fullsize-mixed")
    except RuntimeError as e:
        return run.done(c, "error", str(e))
    pts = run_summary(run, FAULT_ADV, FAULT_ROLE)["points"]
    try:
        s.on()
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync"])
        s.c.native("role-read-errors 1")
        s.play(["text 1", "sync"])
        st = s.look("failed")["state"]
        err = st.get("error") or ""
        c.observe("error", err)
        c.check(st["screen"] == "error" and err.startswith(f"{FAULT_ADV}/{role_file(run)}: ") and
                err.endswith("can't be read"), f"the failed read reached {st['screen']}: {err!r}")
        c.check(s.card_saves() == saves, "the failed load changed the save files")
        s.play(["key enter", "sync"])
        resumed_as_walkthrough(c, s.look("retried"), own, pts, cut, "after Enter")
        c.check(s.card_saves() == saves, "the save files changed")
        s.close()
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def storage_write_error(run, cid):
    """A save's write fails (the card refuses it after the slot was opened): the move plays,
    the footer says saving failed, the slot being written is left torn and the other keeps the
    previous save; after an unplug the role resumes at that previous save, as in the
    walkthrough. The same move then saves, and after an unplug resumes there."""
    c = run.case(cid)
    try:
        s, saves, own, cut = storage_session(run, c)
    except RuntimeError as e:
        return run.done(c, "error", str(e))
    r = run_summary(run, FAULT_ADV, FAULT_ROLE)
    pts = r["points"]
    first = next_save(pts, cut)
    moves = r["commands"][pts[cut]["cmd"]:pts[first]["cmd"]]
    try:
        s.on()
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync", "text 1", "sync"])
        s.c.native("save-write-errors 1")
        s.play(moves)
        look = s.look("unsaved")
        c.check(native_model_state(look["state"]) == model_state(pts[first]),
                f"the move reached {native_model_state(look['state'])}")
        c.check(footer_warns(look["rows"]), f"no warning that saving failed: {look['rows'][-1:]}")
        after = s.card_saves()
        changed = sorted(k for k in set(after) | set(saves) if after.get(k) != saves.get(k))
        c.observe("torn", ",".join(f"{k}:{len(after.get(k, b''))}B" for k in changed))
        c.check(len(changed) == 1 and len(after.get(changed[0], b"")) < len(saves.get(changed[0], b"x")) and
                all(after[k] == saves[k] for k in saves if k not in changed),
                f"the failed write changed {changed}")
        s.cycle()
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync", "text 1", "sync"])
        resumed_as_walkthrough(c, s.look("resumed"), own, pts, cut, "after the failed save and an unplug")
        s.play(moves)
        look = s.look("saved")
        c.check(not footer_warns(look["rows"]), "the warning stayed after a save that worked")
        s.cycle()
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync", "text 1", "sync"])
        st = s.look("resumed-after")["state"]
        c.check(st["screen"] == "scene" and native_model_state(st) == model_state(pts[first]),
                f"after the save that worked the role resumed at {native_model_state(st)}")
        s.close()
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def bridge_native_actions(run, cid):
    """The bridge's `native` actions (harness/bridge.cpp): each known one changes the board as
    `card=` and the faults' effects show; an unknown or malformed one answers err and changes
    nothing; a line the bridge doesn't take (upper case, too long) reaches the firmware, whose
    parser refuses it, and the session goes on."""
    s = run.session(cid.split(".", 1)[1], variant="fullsize", headless_check=False)
    c = run.case(cid)
    s.twin.disabled = True   # no game keys to follow
    try:
        s.on()
        s.play([f"text {FULLSIZE_ENTRY[FAULT_ADV]}", "sync", "text 1", "sync"])   # a role file opens
        c.check(s.c.native()["card"] == "mounted", "the card isn't mounted after a load")
        c.check(s.c.native("card-out")["card"] == "out", "card-out: the card isn't out")
        c.check(s.c.native()["card"] == "out", "the card came back by itself")
        c.check(s.c.native("card-in")["card"] == "in", "card-in: the card isn't in (a stale mount)")
        for action in ("bogus", "card-out now", "save-write-errors x", "save-write-errors 1234567",
                       "save-write-errors", "role-read-errors -1"):
            reply = s.c.cmd(f"native {action}", check=False)
            c.check(reply.kind == "err" and "bad-action" in reply.tail, f"native {action!r} answered {reply.kind} "
                    f"{reply.tail!r}")
        c.check(s.c.native()["card"] == "in", "a refused action changed the card")
        for line in ("native Card-out", "native " + "a" * 41):
            reply = s.c.cmd(line, check=False)
            c.check(reply.kind == "err" and "bad-action" not in reply.tail,
                    f"{line[:20]!r}: answered {reply.kind} {reply.tail!r} (the firmware should refuse it)")
        c.check(s.c.native()["card"] == "in", "the session didn't go on after the refused lines")
        s.close()
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


STORAGE_CASES = [("storage.card-absent-at-power-on", storage_card_absent),
                 ("storage.card-pulled-mid-game", storage_card_pulled),
                 ("storage.read-error-mid-load", storage_read_error),
                 ("storage.write-error-during-save", storage_write_error)]


def storage_groups():
    return [("bridge-native-actions", lambda r: bridge_native_actions(r, "bridge.native-actions"),
             ["bridge.native-actions"], False)] + [
        (cid.split(".", 1)[1], lambda r, cid=cid, fn=fn: fn(r, cid), [cid], False) for cid, fn in STORAGE_CASES]


def package_fault_groups():
    groups = [(f"pkg-{name}", lambda r, cid=f"d2.package.{name}", fault=fault, says=says:
               d2_package_fault(r, cid, fault, says), [f"d2.package.{name}"], False)
              for name, fault, says in PACKAGE_FAULTS]
    cid = "d2.package.other-content-version-plays"
    return groups + [("pkg-other-version", lambda r: d2_package_other_version(r, cid), [cid], False)]


# --- compiled-content controls (--backend d2) -----------------------------------------------

def d2_control(run, cid, variant, other, error_file, error_says, headless_check=None):
    """One build on a card it can't play (the other build's, or a damaged package beside its
    TOML): choosing a role stops on the engine's error screen, naming the file this build reads;
    Enter tries again and stops there again; nothing is written. The oracle, reading roles as
    this build does, shows the same screens. With other=True the session runs --control-native
    (the TOML test build) and expects toml. tandem-headless doesn't cross-check the compiled
    build on a TOML card or a damaged package: its --compiled compiles the package from the TOML
    beside it, so it never sees one missing or damaged."""
    expect = ("toml" if run.backend == "d2" else "d2") if other else run.backend
    binary = run.control_native if other else run.native
    if binary is None:
        c = run.case(cid, expect=expect)
        return run.done(c, "error", "no --control-native: the control needs the other build")
    if headless_check is None:
        headless_check = not (expect == "d2" and variant.endswith("-toml"))
    s = run.session(cid.split(".", 1)[1], variant=variant, binary=binary, compiled=expect == "d2", expect=expect,
                    headless_check=headless_check)
    c = run.case(cid, expect=expect)
    try:
        hello = s.on()
        c.observe("hello.fw", hello["fw"])
        c.check(("-d2" in hello["fw"]) == (expect == "d2"), f"fw {hello['fw']} is not the {expect} build")
        s.navigate(1, 1)
        look = s.look("refused")
        st = look["state"]
        c.observe("error", st.get("error") or "")
        c.check(st["screen"] == "error", f"choosing the role reached {st['screen']}/{st['role']}/{st['scene']}")
        c.check((st.get("error") or "").startswith(f"{fixture.FOLDER}/{error_file}: ") and
                error_says in (st.get("error") or ""), f"the error says {st.get('error')!r}")
        s.play(["key enter", "sync"])
        again = s.look("retried")
        c.check(again["state"]["screen"] == "error", f"Enter on an unchanged card reached {again['state']['screen']}")
        s.compare(c, ["refused", "retried"], pngs=["refused"])
        s.close()
        c.check(not os.path.exists(os.path.join(s.card, "tandem", "saves")) or not s.card_saves(),
                f"the refused card holds saves {sorted(s.card_saves())}")
        c.check(tree(os.path.join(s.card, "tandem", "adventures")) == tree(s.twin.content),
                "the adventures on the card changed")
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def d2_mixed(run, cid, other):
    """Both forms of the same content on one card (each role's TOML with its package beside
    it): each build reads only its own form, whatever else is there. Play r1, switch to r2 and
    back; every point equals the reference reading the same form, and the saves too."""
    expect = ("toml" if run.backend == "d2" else "d2") if other else run.backend
    binary = run.control_native if other else run.native
    if binary is None:
        c = run.case(cid, expect=expect)
        return run.done(c, "error", "no --control-native: the control needs the other build")
    s = run.session(cid.split(".", 1)[1], variant="stagec-mixed", binary=binary, compiled=expect == "d2",
                    expect=expect)
    c = run.case(cid, expect=expect)
    try:
        s.on()
        s.navigate(1, 1)
        for _ in range(3):
            s.act()
        s.look("r1")
        s.leave_to_roles()
        s.play(["text 2", "sync"])
        s.act()
        s.look("r2")
        s.leave_to_roles()
        s.play(["text 1", "sync"])
        back = s.look("r1-again")
        c.check(back["state"]["scene"] == s.looks["r1"]["state"]["scene"], "r1 didn't come back where it was")
        s.compare(c, ["r1", "r2", "r1-again"], pngs=["r1"])
        s.close()
        for boot, same, detail in s.save_checks:
            c.check(same, f"boot {boot}: saves differ from the reference: {detail}")
        opens = backend.read_content_log(s.dev.content_log)
        c.metric("role_files_opened", sum(1 for _, k, _ in opens if k in backend.ROLE_KINDS))
        run.done(c)
    except (ProtocolFault, RuntimeError, SessionTimeout, OSError) as e:
        abort(run, s, {}, e)


def d2_damaged_beside_toml(run):
    """The compiled build never falls back to a role's TOML: on the mixed card with r1's package
    damaged (its TOML still beside it), choosing r1 stops on the package's error, and the
    session's content log shows no role TOML opened (its backend must be d2, not mixed). The
    card with the package missing and only TOML is d2.control.d2-build-on-toml-card's."""
    variant_from(run, "stagec-mixed-damaged", "stagec-mixed", fault_header_byte, fixture.FOLDER)
    d2_control(run, "d2.control.damaged-package-beside-toml", "stagec-mixed-damaged", False, "r1.tpk",
               "the package header is damaged", headless_check=False)


def d2_groups():
    return [
        ("d2-on-toml", lambda r: d2_control(r, "d2.control.d2-build-on-toml-card", "stagec-toml", False,
                                            "r1.tpk", "the package is missing"),
         ["d2.control.d2-build-on-toml-card"], False),
        ("toml-on-d2", lambda r: d2_control(r, "d2.control.toml-build-on-package-card", "stagec", True,
                                            "r1.toml", "not found"),
         ["d2.control.toml-build-on-package-card"], False),
        ("d2-damaged-beside-toml", d2_damaged_beside_toml, ["d2.control.damaged-package-beside-toml"], False),
        ("mixed-d2", lambda r: d2_mixed(r, "d2.mixed-card.d2-build-reads-packages", False),
         ["d2.mixed-card.d2-build-reads-packages"], False),
        ("mixed-toml", lambda r: d2_mixed(r, "d2.mixed-card.toml-build-reads-toml", True),
         ["d2.mixed-card.toml-build-reads-toml"], False),
    ]


# --- the run -------------------------------------------------------------------------------

PROXY_CASES = ["fault.proxy.truncate-terminal", "fault.proxy.truncate-dump-chunk", "fault.proxy.garbage-lines",
               "fault.proxy.corrupt-dump-chunk", "fault.proxy.corrupt-terminal-value",
               "fault.proxy.stray-partial-line", "fault.proxy.duplicate-terminal",
               "fault.proxy.duplicate-dump-chunk", "fault.proxy.delay-within-timeout",
               "fault.proxy.delay-past-timeout", "fault.proxy.drop-terminal", "fault.input.cut-command",
               "fault.input.stale-cut-command"]
RESET_CASES = ["fault.reset-mid-reveal-after-save", "fault.reset-in-menu", "fault.reset-at-role-list",
               "fault.reset-twice-quickly", "fault.unexpected-reset", "fault.process-death-idle",
               "fault.process-death-mid-dump"]


def plan(mode, args):
    """(session group, function, every case id it reports, whether it runs only the wanted
    ones). The ids are exact: they are registered before the group runs."""
    d2 = getattr(args, "backend", "toml") == "d2"
    fast = [
        ("stage-c", stage_c, ["proto.hello-and-library", "stagec.c1.r1-fresh-load", "stagec.c2.r2-fresh-load",
                              "stagec.c3a.r1-three-saves", "stagec.c3b.power-cycle-resume",
                              "stagec.c4.ten-switches", "alloc.flat-10-switches"]
         + (["d2.package-held-whole", "d2.package-freed-on-leave"] if d2 else [])
         + ["stagec.saves-match-reference", "stagec.s3-status-summary"],
         False),
        ("walk-archivist", lambda r: walkthrough(r, "compare.archivist-walkthrough", "archivist.keys", 9),
         ["compare.archivist-walkthrough"], False),
        ("walk-gardener", lambda r: walkthrough(r, "compare.gardener-walkthrough", "gardener.keys", 6),
         ["compare.gardener-walkthrough"], False),
        ("cut-first", lambda r: fault_power_cut(r, "fault.power-cut-first-save", 0, 0),
         ["fault.power-cut-first-save"], False),
        ("cut-third", lambda r: fault_power_cut(r, "fault.power-cut-third-save", 2, 2),
         ["fault.power-cut-third-save"], False),
        ("freeze-thaw", lambda r: fault_freeze(r, True), ["fault.freeze-then-thaw"], False),
        ("freeze-dead", lambda r: fault_freeze(r, False), ["fault.freeze-unresponsive"], False),
        ("proxy", proxy_faults, PROXY_CASES, True),
        ("resets", fault_resets, RESET_CASES, True),
        ("kills-3", lambda r: fault_random_kills(r, "fault.random-kills-3", 3), ["fault.random-kills-3"], False),
    ] + (fullsize_groups("d2") + d2_compat_groups() + package_fault_groups() + storage_groups() + d2_groups()
         if d2 else [])
    if mode == "fast":
        return fast
    n = args.deep_switches
    freed = (lambda tag: [f"d2.package-freed-on-leave-{tag}"] if d2 else [])
    fs32 = [("fullsize-32k-switches", lambda r: endurance_fullsize(r, f"endurance.fullsize-32k-switches-{n}",
                                                                   "fullsize_32k", n, max(n // 20, 1)),
             [f"endurance.fullsize-32k-switches-{n}", f"alloc.flat-fullsize-32k-switches-{n}",
              "d2.package-held-whole-fullsize-32k", "d2.package-freed-on-leave-fullsize-32k"], False)] if d2 else []
    return fast + ([] if d2 else fullsize_groups("toml") + storage_groups()) + [
        ("switches-100", lambda r: endurance_switches(r, "endurance.switches-100", 100, 10),
         ["endurance.switches-100", "alloc.flat-switches-100"] + freed("switches-100"), False),
        ("switches-deep", lambda r: endurance_switches(r, f"endurance.switches-{n}", n, max(n // 20, 1)),
         [f"endurance.switches-{n}", f"alloc.flat-switches-{n}"] + freed(f"switches-{n}"), False),
    ] + fs32 + [
        ("to-ending", lambda r: endurance_to_ending(r, "endurance.both-roles-to-ending", 7, 5),
         ["endurance.both-roles-to-ending"], False),
        ("kills-20", lambda r: fault_random_kills(r, "fault.random-kills-20", 20), ["fault.random-kills-20"], False),
    ]


def unmatched_filters(args):
    """The --cases patterns that match no case this mode and backend would run."""
    known = ["env.fixture", "reference.oracle-matches-headless"] + [i for _, _, ids, _ in plan(args.mode, args)
                                                                     for i in ids]
    return [p for p in (args.cases or []) if not any(fnmatch.fnmatch(i, p) for i in known)]


def run_sessions(run, groups, limit_s):
    """Runs each group from plan() that has a wanted case. Its cases are registered first and
    settled after, so a session that dies, times out or returns early reports each planned
    case (as `error` if it never finished) instead of dropping it."""
    for name, fn, ids, filtered in groups:
        if not any(run.wanted(i) for i in ids):
            continue
        results.stderr(f"stagec: {name}")
        ts = time.monotonic()
        wanted = [i for i in ids if run.wanted(i)] if filtered else list(ids)
        run.register(wanted)
        registered = [c for c in run.cases if c.id in wanted and c.result is None]
        why = "the session ended without running this case"
        signal.setitimer(signal.ITIMER_REAL, limit_s)
        # A case made before its group's first session belongs to no session (not the last
        # group's): its evidence is its own, or it sets c.session itself.
        run.active_session = None
        try:
            fn(run)
        except Exception as e:  # noqa: BLE001  (SessionTimeout, or a fault the session didn't catch)
            fail_not_a_scene(run, e)
            why = f"the session stopped: {type(e).__name__}: {e}"[:400]
            results.stderr(f"stagec: {name}: {why}")
            if not isinstance(e, SessionTimeout):
                results.stderr(traceback.format_exc())
            for s in run.sessions:
                try:
                    s.dev.power_off("unplug")
                except Exception:  # noqa: BLE001
                    pass
        finally:
            signal.setitimer(signal.ITIMER_REAL, 0)
        run.settle(registered, why)
        run.timings[name] = time.monotonic() - ts


def on_alarm(signum, frame):
    raise SessionTimeout("the session passed its wall-clock limit")


def main(argv=None):
    ap = argparse.ArgumentParser(prog="stagec.py", description=__doc__.split("\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__.split("\n", 2)[2])
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run", help="run the suite")
    r.add_argument("--native", required=True, help="tandem-fw-native-test")
    r.add_argument("--headless", required=True, help="tandem-headless")
    r.add_argument("--oracle", required=True, help="tandem-stagec-oracle (the reference for screen text and state)")
    r.add_argument("--content", required=True, help="the repository's content/ folder (example, lighthouse)")
    r.add_argument("--out", required=True, help="a new or empty folder for this run")
    r.add_argument("--mode", choices=("fast", "deep"), default="fast")
    r.add_argument("--pace", type=float, default=0.0, help="virtual time per wall time (0: free, 1: device speed)")
    r.add_argument("--seed", type=int, default=20261220)
    r.add_argument("--deep-switches", type=int, default=1000, help="role switches in the deep endurance run")
    r.add_argument("--fault-timeout", type=float, default=1.0, help="the client's bound in fault cases, seconds")
    r.add_argument("--session-limit-s", type=float, default=900.0, help="wall-clock limit per session")
    r.add_argument("--cases", action="append", default=[], help="run only sessions with a case id matching this glob")
    r.add_argument("--repo", help="the Tandem checkout: named in the results, and where the walkthroughs' key "
                                  "scripts and status_summary.py are read (default: this file's)")
    r.add_argument("--backend", choices=backend.BACKENDS, default="toml",
                   help="the build under test: toml (tandem-fw-native-test) or d2 (tandem-fw-native-test-d2, on "
                        "compiled-only cards staged by --headless's compile)")
    r.add_argument("--control-native", help="--backend d2: the other build (tandem-fw-native-test), for the controls "
                                            "that run each build on the other's card (required with d2)")
    r.add_argument("--no-build-record", action="store_true", help="don't check the build records of --native, --control-native, "
                        "--oracle and --headless (harness/build_record.cmake): for a wrapper script or a binary built "
                        "elsewhere; the results and summary.md say they weren't checked")
    f = sub.add_parser("fixture", help="write the synthetic fixture")
    f.add_argument("--out", required=True, help="a new folder: the adventure (with --fullsize: one folder per "
                                                "full-size adventure)")
    f.add_argument("--fullsize", action="store_true", help="the full-size fixtures (fullsize_24k, fullsize_32k) "
                                                          "instead of the capacity fixture")
    args = ap.parse_args(argv)

    if args.cmd == "fixture":
        if os.path.exists(args.out):
            results.stderr(f"stagec: {args.out} exists")
            return 2
        if args.fullsize:
            summary = fixture.write_fullsize(args.out)
            print(json.dumps({"version": 1, "fixtures": {
                adv: {role: {k: v for k, v in r.items() if k not in ("steps", "commands", "saves", "points")}
                      | {"walk_saves": len(r["saves"])} for role, r in roles.items()}
                for adv, roles in summary.items()}}, indent=2))
            return 0
        sizes = fixture.write(args.out)
        print(json.dumps({"version": 1, "fixture": fixture.FIXTURE_ID, "files": sizes}))
        return 0

    if args.backend == "d2" and not args.control_native:
        results.stderr("stagec: --backend d2 needs --control-native (the TOML test build) for its controls")
        return 2
    for tool in (args.native, args.headless, args.oracle) + ((args.control_native,) if args.control_native else ()):
        if not os.access(tool, os.X_OK):
            results.stderr(f"stagec: {tool} is not an executable")
            return 3
    if not os.path.isdir(os.path.join(args.content, "example")):
        results.stderr(f"stagec: {args.content} has no example/ adventure")
        return 2
    if os.path.exists(args.out) and os.listdir(args.out):
        results.stderr(f"stagec: {args.out} is not empty; a run starts in a new folder")
        return 2
    if args.pace < 0 or args.fault_timeout <= 0 or args.deep_switches < 1:
        results.stderr("stagec: --pace >= 0, --fault-timeout > 0, --deep-switches >= 1")
        return 2
    unmatched = unmatched_filters(args)
    if unmatched:
        results.stderr(f"stagec: --cases {', '.join(unmatched)} match no case of --mode {args.mode} --backend "
                       f"{args.backend}: a filter that selects nothing would report a run that tested nothing")
        return 2
    # A binary built from other sources than the tree now holds is refused, never run: a
    # source put back with an old time doesn't make the build rebuild (build_record.py).
    # tandem-headless too: it compiles the D2 and full-size cards, so one built before a
    # compiler change stages cards the tree's own compiler can't make, and the suite passes.
    stale = None if args.no_build_record else build_record.refusal(
        [t for t in (args.native, args.control_native, args.oracle, args.headless) if t])
    if stale:
        results.stderr(f"stagec: {stale}")
        return 3
    if args.no_build_record:
        results.stderr(f"stagec: {build_record.UNCHECKED}")
    os.makedirs(args.out, exist_ok=True)
    run = Run(args)
    run.repo = os.path.abspath(args.repo or os.path.join(HERE, "..", "..", ".."))
    started = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    t0 = time.monotonic()
    sizes = stage_contents(run)
    run.register(["env.fixture"])
    case_fixture(run, sizes)
    run.settle([c for c in run.cases if c.id == "env.fixture"], "the fixture check didn't finish")
    signal.signal(signal.SIGALRM, on_alarm)
    run_sessions(run, plan(args.mode, args), args.session_limit_s)
    run.active_session = None
    run.register(["reference.oracle-matches-headless"])
    reference_case(run)
    run.settle([c for c in run.cases if c.id == "reference.oracle-matches-headless"], "the reference check didn't finish")
    run.finalize_boots()
    run.finalize_backend()
    rev = results.git_revision(run.repo)
    harness = results.git_revision(HERE)[0]
    doc = results.document(SUITES[args.backend], rev, harness, results.toolchain(run.native, run.headless, run.oracle),
                           started, time.monotonic() - t0, run.cases)
    doc["toolchain"]["pace"] = args.pace
    doc["toolchain"]["mode"] = args.mode
    doc["toolchain"]["backend"] = args.backend
    doc["toolchain"]["build_record"] = "not checked" if args.no_build_record else "matched"
    # The results name --repo's revision. Whether --repo holds the files the native binary was
    # built from (its build record names them), so results that name another revision say so.
    status, differ = build_record.sources_status(run.native, run.repo, checked=not args.no_build_record)
    doc["revision"]["native_sources"], doc["revision"]["native_sources_differ"] = status, differ
    if differ:
        results.stderr(f"stagec: --repo {run.repo} doesn't hold the sources {run.native} was built from "
                       f"({len(differ)} differ: {', '.join(differ[:5])}{', ...' if len(differ) > 5 else ''}): the "
                       "results name --repo's revision, not the binary's")
    if args.control_native:
        doc["toolchain"]["control_native"] = results.toolchain(run.control_native, None, None)["native"]
    doc["toolchain"]["session_wall_s"] = {k: round(v, 3) for k, v in run.timings.items()}
    results.write(run.out, doc, ATTENTION)
    print(json.dumps(doc, indent=1))
    return results.exit_code(doc)


if __name__ == "__main__":
    sys.exit(main())

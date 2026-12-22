"""The suite's fail-closed verdicts, through the functions the cases call: Session.compare
(native against the reference), alloc_case (flat live memory) and expect_fault (a fault
must be detected, in time)."""

import os
import sys
import tempfile
import time
import types
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import pngio  # noqa: E402
import results  # noqa: E402
import stagec  # noqa: E402
from protocol import LinkClosed, MalformedReply, Timeout, fnv1a64, text_hash  # noqa: E402
from session import Session  # noqa: E402

W, H = 6, 4
ROWS = ["Room 000", "chalk tunnel", "Enter: act"]


def native_look(pixels, rows=ROWS, scene="s000", dump_hash=None, panel=None, panel_size=(W, H), owner="engine",
                presents="7"):
    h = fnv1a64(pixels)
    return {"state": {"screen": "scene", "role": "r1", "scene": scene, "flags": [], "items": []},
            "rows": rows, "screen": {"hash": text_hash(rows), "source": "game", "truncated": False},
            "frame": {"hash": h, "w": str(W), "h": str(H), "panel": owner, "presents": presents},
            "pixels": pixels, "w": W, "h": H,
            "dump": {"hash": dump_hash or h}, "screen_hash_ok": True, "mem": None,
            "native": {"panel": panel or h, "panel_w": str(panel_size[0]), "panel_h": str(panel_size[1])}}


class StubTwin:
    disabled = False

    def __init__(self, segments):
        self.segments = segments

    def peek(self):
        return self.segments


class Compare(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.pixels = [(i * 977) & 0xFFFF for i in range(W * H)]
        ref_png = os.path.join(self.tmp.name, "ref.png")
        pngio.write_rgb565(ref_png, W, H, self.pixels)
        self.ref = {"frameHash": fnv1a64(self.pixels), "screenText": "\n".join(ROWS) + "\n", "png": ref_png,
                    "snapshot": {"screen": "scene", "roleId": "r1", "sceneId": "s000", "flags": [], "items": []}}

    def session(self, look, ref):
        s = Session.__new__(Session)
        s.run = types.SimpleNamespace(out=self.tmp.name)
        s.name = "t"
        s.looks = {"p": look}
        s.twin = StubTwin({"p": ref})
        return s

    def compare(self, look, ref=None):
        case = results.Case("x")
        self.session(look, ref or self.ref).compare(case, ["p"])
        return case.finish()

    def test_identical(self):
        c = self.compare(native_look(self.pixels))
        self.assertEqual(c.result, "pass", c.detail)
        self.assertEqual(c.observations["p.frame"], fnv1a64(self.pixels))

    def test_a_frame_difference_fails_and_draws_it(self):
        changed = list(self.pixels)
        changed[7] ^= 0xFFFF
        c = self.compare(native_look(changed))
        self.assertEqual(c.result, "fail")
        self.assertIn("frame", c.detail)
        self.assertEqual(c.observations["p.pixels_differing"], 1)
        self.assertEqual(sorted(os.path.basename(a) for a in c.artifacts),
                         ["p-diff.png", "p-native.png", "p-reference.png", "p-side.png"])
        w, h, diff = pngio.read_rgb565(os.path.join(self.tmp.name, "png", "t", "p-diff.png"))
        self.assertEqual(diff[7], pngio.rgb_to_rgb565(255, 0, 255))

    def test_a_screen_text_difference_fails_and_names_the_row(self):
        c = self.compare(native_look(self.pixels, rows=["Room 000", "chalk tunnels", "Enter: act"]))
        self.assertEqual(c.result, "fail")
        self.assertIn("row 1", c.observations["p.first_screen_difference"])

    def test_a_state_difference_fails(self):
        c = self.compare(native_look(self.pixels, scene="s001"))
        self.assertEqual(c.result, "fail")
        self.assertIn("state", c.detail)

    def test_a_dump_that_disagrees_with_frame_fails(self):
        c = self.compare(native_look(self.pixels, dump_hash="0" * 16))
        self.assertEqual(c.result, "fail")

    def test_a_panel_that_doesnt_show_the_frame_fails(self):
        # `frame` hashes the engine's buffer; a firmware that never pushes it to the panel
        # still reports the right frame.
        c = self.compare(native_look(self.pixels, panel="0" * 16))
        self.assertEqual(c.result, "fail")
        self.assertIn("the panel shows", c.detail)

    def test_a_frame_the_firmware_says_isnt_on_the_panel_fails(self):
        c = self.compare(native_look(self.pixels, owner="adapter"))
        self.assertEqual(c.result, "fail")
        self.assertIn("panel=adapter", c.detail)

    def test_a_frame_never_presented_fails(self):
        # The protocol's present counter: a game frame on the panel was presented at least once.
        c = self.compare(native_look(self.pixels, presents="0"))
        self.assertEqual(c.result, "fail")
        self.assertIn("presents=0", c.detail)

    def test_a_panel_of_another_size_fails(self):
        c = self.compare(native_look(self.pixels, panel_size=(H, W)))
        self.assertEqual(c.result, "fail")

    def test_no_reference_fails(self):
        case = results.Case("x")
        s = self.session(native_look(self.pixels), self.ref)
        s.twin = StubTwin({})
        s.twin.disabled = True
        s.compare(case, ["p"])
        self.assertEqual(case.finish().result, "fail")

    def test_no_reference_point_fails(self):
        case = results.Case("x")
        s = self.session(native_look(self.pixels), self.ref)
        s.twin = StubTwin({})
        s.compare(case, ["p"])
        self.assertEqual(case.finish().result, "fail")


BASE = (13, 69184)


def points(roles, r1=None, consistency=None, baseline=BASE):
    return {"roles": roles, "scenes": {"r1": r1 or [(122, 106304)] * 3, "r2": []}, "baseline": baseline,
            "consistency": consistency if consistency is not None else [True] * len(roles)}


class Alloc(unittest.TestCase):
    def run_case(self, pts, warmup=1):
        run = types.SimpleNamespace(cases=[])
        run.case = lambda cid: (lambda c: (setattr(c, "t0", time.monotonic()), c)[1])(results.Case(cid))
        run.done = lambda case, result=None, detail=None: (case.metric("wall_s", 0.0), case.finish(result, detail))[1]
        return stagec.alloc_case(run, "alloc.t", pts, warmup=warmup)

    def test_flat_and_back_to_the_baseline(self):
        c = self.run_case(points([BASE] * 11))
        self.assertEqual(c.result, "pass", c.detail)
        self.assertEqual(c.metrics["role_list.live_b.spread"], 0)
        self.assertEqual(c.metrics["role_list.kept_b.max"], 0)

    def test_a_leak_per_switch_fails(self):
        c = self.run_case(points([(13, 69184 + 16 * i) for i in range(11)]))
        self.assertEqual(c.result, "fail")
        self.assertEqual(c.metrics["role_list.live_b.growth_per_switch"], 16)

    def test_a_first_switch_that_keeps_memory_fails_even_if_flat_later(self):
        c = self.run_case(points([(14, 69280)] + [BASE] * 10))
        self.assertEqual(c.result, "fail")
        self.assertIn("kept memory", c.detail)

    def test_a_role_that_loads_bigger_each_time_fails(self):
        c = self.run_case(points([BASE] * 5, r1=[(122, 106304), (122, 106304), (123, 106400)]))
        self.assertEqual(c.result, "fail")

    def test_inconsistent_counts_fail(self):
        c = self.run_case(points([BASE] * 3, consistency=[True, False, True]))
        self.assertEqual(c.result, "fail")

    def test_a_constant_leftover_after_leaving_a_role_fails(self):
        c = self.run_case(points([(14, 69280)] * 11))
        self.assertEqual(c.result, "fail")
        self.assertEqual(c.metrics["role_list.kept_b.max"], 96)
        self.assertIn("kept memory", c.detail)

    def test_missing_counts_are_an_error_not_a_skip(self):
        self.assertEqual(self.run_case(points([None] * 3)).result, "error")
        self.assertEqual(self.run_case(points([])).result, "error")
        self.assertEqual(self.run_case(points([BASE] * 3, baseline=None)).result, "error")


class Freed(unittest.TestCase):
    """freed_case: the package block goes on every leave, small leftovers aside."""
    SIZES = {"r1": 21739, "r2": 20379}

    def run_case(self, pts):
        run = types.SimpleNamespace(cases=[])
        run.case = lambda cid: (lambda c: (setattr(c, "t0", time.monotonic()), c)[1])(results.Case(cid))
        run.done = lambda case, result=None, detail=None: (case.metric("wall_s", 0.0), case.finish(result, detail))[1]
        return stagec.freed_case(run, "d2.t", pts, self.SIZES)

    def test_back_to_the_baseline_passes(self):
        c = self.run_case(points([BASE] * 10))
        self.assertEqual(c.result, "pass", c.detail)
        self.assertEqual(c.metrics["kept_b.max"], 0)

    def test_a_few_small_blocks_kept_still_pass(self):
        c = self.run_case(points([(15, BASE[1] + 104)] * 10))
        self.assertEqual(c.result, "pass", c.detail)
        self.assertEqual(c.metrics["kept_b.max"], 104)

    def test_a_package_kept_on_one_leave_fails(self):
        c = self.run_case(points([BASE] * 5 + [(14, BASE[1] + 21739)] + [BASE] * 4))
        self.assertEqual(c.result, "fail")
        self.assertIn("after leave 6", c.detail)

    def test_a_kilobyte_kept_fails(self):
        self.assertEqual(self.run_case(points([(14, BASE[1] + 1024)])).result, "fail")
        self.assertEqual(self.run_case(points([(14, BASE[1] + 1023)])).result, "pass")

    def test_missing_counts_are_an_error_not_a_skip(self):
        self.assertEqual(self.run_case(points([None] * 3)).result, "error")
        self.assertEqual(self.run_case(points([])).result, "error")
        self.assertEqual(self.run_case(points([BASE] * 3, baseline=None)).result, "error")


class MenuStub:
    """`state` through a role switch: Esc, 3 opens the role list (unless skip_role_list), and
    text 1/2 loads r1/r2. Allocation counts stay flat. Not a model of the firmware."""

    def __init__(self, skip_role_list=False):
        self.st = {"screen": "scene", "role": "r1", "scene": "s000", "flags": [], "items": []}
        self.skip_role_list = skip_role_list
        self.c = self

    def state(self):
        return dict(self.st)

    def mem(self):
        return {"heap_total": "307200", "heap_free": str(307200 - BASE[1])}

    def native(self):
        return {"live_n": str(BASE[0]), "live_b": str(BASE[1])}

    def leave_to_roles(self):
        if not self.skip_role_list:
            self.st.update(screen="title", role="-", scene="-")

    def play(self, commands):
        for cmd in commands:
            if cmd.startswith("text "):
                self.st.update(screen="scene", role="r1" if cmd.endswith("1") else "r2", scene="s000")

    def look(self, label, dump=True, mem=True):
        pass


class SwitchLoop(unittest.TestCase):
    def run_loop(self, stub, first_load=True):
        c = results.Case("x")
        points = stagec.switch_loop(stub, c, switches=4, label="t", first_load=first_load)
        return c.finish(), points

    def test_loads_are_the_ones_state_shows(self):
        c, points = self.run_loop(MenuStub())
        self.assertEqual(c.result, "pass", c.detail)
        self.assertEqual(points["loads"], 5)

    def test_a_switch_that_never_shows_the_role_list_is_no_load(self):
        c, points = self.run_loop(MenuStub(skip_role_list=True))
        self.assertEqual(c.result, "fail")
        self.assertIn("didn't reach the role list", c.detail)
        self.assertEqual(points["loads"], 1)

    def test_the_first_load_counts_only_when_seen(self):
        self.assertEqual(self.run_loop(MenuStub(), first_load=False)[1]["loads"], 4)


def bare_run(cases=()):
    args = types.SimpleNamespace(out="out", native="n", headless="h", oracle="o", cases=list(cases), seed=1)
    return stagec.Run(args)


def outcome(run):
    return {c.id: c.result for c in run.cases}


class Sessions(unittest.TestCase):
    def test_a_session_that_dies_before_its_first_case_reports_every_case(self):
        def dies(run):
            raise LinkClosed("the device's output ended")
        run = bare_run()
        stagec.run_sessions(run, [("g", dies, ["g.a", "g.b"], False)], 0)
        self.assertEqual(outcome(run), {"g.a": "error", "g.b": "error"})
        self.assertIn("LinkClosed", run.cases[0].detail)

    def test_a_session_that_returns_early_reports_the_rest_as_error(self):
        def partial(run):
            run.done(run.case("g.a"))
        run = bare_run()
        stagec.run_sessions(run, [("g", partial, ["g.a", "g.b"], False)], 0)
        self.assertEqual(outcome(run), {"g.a": "pass", "g.b": "error"})

    def test_a_case_outside_the_plan_is_an_error(self):
        def stray(run):
            run.done(run.case("g.a"))
            run.done(run.case("g.typo"))
        run = bare_run()
        stagec.run_sessions(run, [("g", stray, ["g.a"], False)], 0)
        self.assertEqual(outcome(run), {"g.a": "pass", "g.typo": "error"})

    def test_a_filtered_group_registers_only_the_wanted_cases(self):
        def wanted_only(run):
            for cid in ("g.a", "g.b"):
                if run.wanted(cid):
                    run.done(run.case(cid))
        ran = []
        run = bare_run(cases=["g.b", "h.a"])
        stagec.run_sessions(run, [("g", wanted_only, ["g.a", "g.b"], True),
                                  ("h", lambda r: run.done(run.case("h.a")), ["h.a", "h.b"], False),
                                  ("k", lambda r: ran.append("k"), ["k.a"], False)], 0)
        # h is one session: all its cases are planned once any is wanted. k isn't run at all.
        self.assertEqual(outcome(run), {"g.b": "pass", "h.a": "pass", "h.b": "error"})
        self.assertEqual(ran, [])


class ClassifySaves(unittest.TestCase):
    OLD = b"tandem-save 1\nseq 3\nscene s003\ncrc 0\n"
    NEW = b"tandem-save 1\nseq 5\nscene s005\ncrc 1\n"
    NEWEST = b"tandem-save 1\nseq 4\nscene s004\ncrc 2\n"

    def ref(self):
        return {"a/slot0/r1.sav": self.OLD, "a/slot1/r1.sav": self.NEWEST}

    def written(self):
        return {"a/slot0/r1.sav": self.NEW, "a/slot1/r1.sav": self.NEWEST}

    def test_the_slot_being_written_left_empty_is_torn(self):
        native = {"a/slot0/r1.sav": b"", "a/slot1/r1.sav": self.NEWEST}
        self.assertEqual(stagec.classify_saves(native, self.ref(), self.written()), (["a/slot0/r1.sav"], []))

    def test_a_strict_prefix_of_the_record_being_written_is_torn(self):
        native = {"a/slot0/r1.sav": self.NEW[:9], "a/slot1/r1.sav": self.NEWEST}
        self.assertEqual(stagec.classify_saves(native, self.ref(), self.written())[0], ["a/slot0/r1.sav"])

    def test_the_other_slot_shorter_is_not_torn(self):
        native = {"a/slot0/r1.sav": self.OLD, "a/slot1/r1.sav": b""}
        torn, other = stagec.classify_saves(native, self.ref(), self.written())
        self.assertEqual(torn, [])
        self.assertEqual(len(other), 1)

    def test_a_shorter_file_that_isnt_a_prefix_is_not_torn(self):
        native = {"a/slot0/r1.sav": b"garbage", "a/slot1/r1.sav": self.NEWEST}
        self.assertEqual(stagec.classify_saves(native, self.ref(), self.written())[0], [])

    def test_without_a_record_being_written_nothing_is_torn(self):
        native = {"a/slot0/r1.sav": b"", "a/slot1/r1.sav": self.NEWEST}
        torn, other = stagec.classify_saves(native, self.ref(), {})
        self.assertEqual((torn, len(other)), ([], 1))

    def test_a_torn_slot_no_save_rewrote_is_the_same_tear_in_the_next_boot(self):
        # The counterexample: the last kill tears slot0; the resume doesn't save, so the session's
        # closing boot (no kill, no record being written) still holds the same torn slot.
        native = {"a/slot0/r1.sav": b"", "a/slot1/r1.sav": self.NEWEST}
        torn, other = stagec.classify_saves(native, self.ref(), self.written())
        carried = {p: (native.get(p), self.ref().get(p)) for p in torn}
        self.assertEqual(stagec.classify_saves(native, self.ref(), {}, carried), ([], []))

    def test_a_carried_slot_that_changed_is_a_difference(self):
        carried = {"a/slot0/r1.sav": (b"", self.OLD)}
        native = {"a/slot0/r1.sav": b"tandem", "a/slot1/r1.sav": self.NEWEST}
        torn, other = stagec.classify_saves(native, self.ref(), {}, carried)
        self.assertEqual((torn, len(other)), ([], 1))

    def test_a_first_save_torn_before_the_slot_existed(self):
        ref = {"a/slot0/r1.sav": self.OLD}
        native = {"a/slot0/r1.sav": self.OLD, "a/slot1/r1.sav": b""}
        written = {"a/slot0/r1.sav": self.OLD, "a/slot1/r1.sav": self.NEW}
        self.assertEqual(stagec.classify_saves(native, ref, written), (["a/slot1/r1.sav"], []))


class ExpectFault(unittest.TestCase):
    def test_detected_in_time(self):
        c = results.Case("x")

        def boom():
            raise Timeout("late")
        stagec.expect_fault(c, Timeout, boom, bound_s=1.0)
        c.finish()
        self.assertEqual(c.result, "pass")
        self.assertEqual(c.observations["detected"], "timeout")

    def test_an_undetected_fault_fails(self):
        c = results.Case("x")
        stagec.expect_fault(c, MalformedReply, lambda: "accepted")
        self.assertEqual(c.finish().result, "fail")

    def test_the_wrong_fault_fails(self):
        c = results.Case("x")

        def boom():
            raise Timeout("late")
        stagec.expect_fault(c, MalformedReply, boom)
        self.assertEqual(c.finish().result, "fail")

    def test_detected_too_late_fails(self):
        c = results.Case("x")

        def slow():
            time.sleep(0.15)
            raise Timeout("late")
        stagec.expect_fault(c, Timeout, slow, bound_s=0.05)
        self.assertEqual(c.finish().result, "fail")


if __name__ == "__main__":
    unittest.main()

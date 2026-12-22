"""The guard against claiming the compiled-content backend (D2) when the TOML reader ran: the
evidence (backend.py), how a session reads it, how every case records it (Run.finalize_backend),
the per-point check in Session.compare, the references' own reader (Twin) and the staging of
compiled-only cards (compile_root). Fakes stand in for the binaries."""

import os
import stat
import sys
import tempfile
import textwrap
import types
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # the tests' own helpers, under -I too

import backend  # noqa: E402
import results  # noqa: E402
import stagec  # noqa: E402
from session import Session  # noqa: E402
from twin import Twin  # noqa: E402

D2_FW = "0.1.0-native-d2-test"
TOML_FW = "0.1.0-native-test"


def opens(*kinds):
    return [("5eed0001", k, f"/tandem/adventures/a/x.{k}") for k in kinds]


class Evidence(unittest.TestCase):
    def test_counts(self):
        self.assertEqual(backend.classify_counts(1, 0), "d2")
        self.assertEqual(backend.classify_counts(0, 1), "toml")
        self.assertEqual(backend.classify_counts(0, 0), "none")
        self.assertEqual(backend.classify_counts(2, 1), "mixed")

    def test_d2_needs_packages_no_toml_and_every_version_d2(self):
        self.assertEqual(backend.session_backend(opens("adv", "pkg", "pkg"), [D2_FW, D2_FW])[0], "d2")

    def test_a_role_toml_open_is_never_d2(self):
        # A D2 build that falls back to a role's TOML, even once, beside its packages.
        self.assertEqual(backend.session_backend(opens("pkg", "toml"), [D2_FW])[0], "mixed")
        self.assertEqual(backend.session_backend(opens("toml"), [D2_FW])[0], "mixed")

    def test_packages_without_a_d2_version_are_not_d2(self):
        self.assertEqual(backend.session_backend(opens("pkg"), [TOML_FW])[0], "mixed")
        self.assertEqual(backend.session_backend(opens("pkg"), [D2_FW, TOML_FW])[0], "mixed")
        self.assertEqual(backend.session_backend(opens("pkg"), [])[0], "mixed")

    def test_toml(self):
        self.assertEqual(backend.session_backend(opens("adv", "toml"), [TOML_FW])[0], "toml")
        self.assertEqual(backend.session_backend(opens("toml"), [D2_FW])[0], "mixed")

    def test_no_role_file_is_none(self):
        self.assertEqual(backend.session_backend(opens("adv"), [D2_FW])[0], "none")

    def test_an_unreadable_log_line_is_mixed(self):
        log = opens("pkg") + [("?", "unreadable", "garbage")]
        self.assertEqual(backend.session_backend(log, [D2_FW])[0], "mixed")

    def test_reads_the_content_log(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "log")
            self.assertEqual(backend.read_content_log(path), [])
            with open(path, "w") as f:
                f.write("5eed0001 adv /tandem/adventures/a/adventure.toml\n5eed0001 pkg /tandem/adventures/a/r1.tpk\n"
                        "cut\n")
            got = backend.read_content_log(path)
            self.assertEqual([k for _, k, _ in got], ["adv", "pkg", "unreadable"])
            self.assertEqual(got[1][2], "/tandem/adventures/a/r1.tpk")

    def test_tree_digest_follows_bytes_and_names(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "a"))
            with open(os.path.join(d, "a", "r1.tpk"), "wb") as f:
                f.write(b"x")
            first = backend.tree_digest(d)
            with open(os.path.join(d, "a", "r1.tpk"), "wb") as f:
                f.write(b"y")
            self.assertNotEqual(first, backend.tree_digest(d))
            os.rename(os.path.join(d, "a", "r1.tpk"), os.path.join(d, "a", "r2.tpk"))
            self.assertNotEqual(first, backend.tree_digest(d))


class FakeSession:
    def __init__(self, shown, expect="d2"):
        self.shown, self.expect, self.fixture = shown, expect, "stagec:0123"

    def backend(self):
        return self.shown, "fake"


def run_with(*cases, suite="d2"):
    run = stagec.Run.__new__(stagec.Run)
    run.backend = suite
    run.cases = list(cases)
    return run


def case(cid, session, result="pass", expect=None, observed=None):
    c = results.Case(cid)
    c.session = session
    if expect:
        c.backend_expected = expect
    if observed:
        c.observe("backend", observed)
    return c.finish(result)


class BootSession(FakeSession):
    def __init__(self, boots, shown="d2", audit=()):
        super().__init__(shown)
        self.boots = boots
        self.audit = list(audit)

    def unexpected_boots(self):
        return list(self.boots)

    def boot_audit(self):
        return list(self.audit)


def serial_line(boot, reset="poweron"):
    return (f"00:00:00.000 > [tandem] status v=1 ev=boot up_ms=0 heap_total=307200 fw=0.1.0-test-d2 "
            f"boot={boot} reset={reset} disp_w=240 disp_h=135\n")


def session_folder(logs, restarts):
    """A session's folder as the bridge leaves it: serial-NN.log per power-on (its boots'
    status lines, other lines between) and device-stderr.log with its esp_restart() lines."""
    d = tempfile.mkdtemp()
    for n, boots in enumerate(logs, 1):
        with open(os.path.join(d, f"serial-{n:02d}.log"), "w", encoding="latin-1") as f:
            for i, b in enumerate(boots):
                f.write(serial_line(b, "poweron" if i == 0 else "sw"))
                f.write("00:00:00.100 > [tandem] test 1001 ok hello proto=2 boot=%s\n" % b)
    with open(os.path.join(d, "device-stderr.log"), "w", encoding="latin-1") as f:
        f.write("native: some other line\n" + "native: esp_restart()\n" * restarts)
    return d


class FinalizeBoots(unittest.TestCase):
    def test_an_unplanned_boot_fails_every_case_of_its_session(self):
        s = BootSession(["0badb007"])
        cases = [case("a", s), case("b", s, result="info"), case("c", s, result="skip")]
        run_with(*cases).finalize_boots()
        for c in cases:
            self.assertEqual(c.result, "fail", c.id)
            self.assertIn("0badb007", c.detail)

    def test_a_case_that_plans_the_boot_keeps_its_result(self):
        c = case("fault.unexpected-reset", BootSession(["0badb007"]))
        c.unplanned_boots_ok = True
        run_with(c).finalize_boots()
        self.assertEqual(c.result, "pass")

    def test_any_session_of_a_multi_session_case_counts(self):
        c = case("handover", None)
        c.sessions = [BootSession([]), BootSession(["0badb007"])]
        run_with(c).finalize_boots()
        self.assertEqual(c.result, "fail")

    def test_no_boots_and_no_session_change_nothing(self):
        a, b = case("a", BootSession([])), case("env.fixture", None)
        run_with(a, b).finalize_boots()
        self.assertEqual((a.result, b.result), ("pass", "pass"))

    def test_a_session_counts_every_power_ons_client(self):
        s = Session.__new__(Session)
        s.clients = [types.SimpleNamespace(unexpected_boots=[]), types.SimpleNamespace(unexpected_boots=["1"]),
                     types.SimpleNamespace(unexpected_boots=["2", "3"])]
        self.assertEqual(s.unexpected_boots(), ["1", "2", "3"])


    def test_a_boot_only_the_bridge_recorded_fails_every_case_of_its_session(self):
        s = BootSession([], audit=["4 boot(s) in the serial logs, the session made 3"])
        cases = [case("a", s), case("b", s, result="xfail")]
        run_with(*cases).finalize_boots()
        for c in cases:
            self.assertEqual(c.result, "fail", c.id)
            self.assertIn("the bridge recorded", c.detail)

    def test_a_case_that_plans_a_boot_isnt_excused_what_the_bridge_recorded(self):
        # unplanned_boots_ok covers the boot the client sees; the injected reset is counted
        # by the session, so any boot the records show beyond it is still unexplained.
        c = case("fault.unexpected-reset", BootSession(["0badb007"], audit=["restarted 2 time(s)"]))
        c.unplanned_boots_ok = True
        run_with(c).finalize_boots()
        self.assertEqual(c.result, "fail")


class BootRecords(unittest.TestCase):
    """session.boot_records/audit_boots: what the bridge wrote against what the session caused.
    The three shapes are the review's attacks (v1, v3, v4) as the bridge recorded them."""

    def audit(self, logs, restarts, power_ons, resets, seen=()):
        from session import audit_boots, boot_records
        boots, n = boot_records(session_folder(logs, restarts))
        return audit_boots(boots, n, power_ons, resets, seen)

    def test_records_that_match_the_session_are_clean(self):
        self.assertEqual(self.audit([["aaaa0001"], ["bbbb0001", "bbbb0002", "bbbb0003"]], 2, power_ons=2, resets=2,
                                    seen=["aaaa0001", "bbbb0001", "bbbb0002", "bbbb0003"]), [])

    def test_a_reboot_after_the_last_command_that_the_client_never_read(self):
        # v4: the boot's status line is in serial-02.log only.
        problems = self.audit([["aaaa0001"], ["bbbb0001", "11ec811a"]], 1, power_ons=2, resets=0, seen=["aaaa0001", "bbbb0001"])
        self.assertTrue(any("3 boot(s) in the serial logs, the session made 2" in p and "11ec811a" in p
                            for p in problems), problems)
        self.assertTrue(any("restarted 1 time(s)" in p for p in problems), problems)

    def test_a_restart_killed_before_it_printed_anything(self):
        # v3: esp_restart() just before a planned unplug; the new boot never printed.
        problems = self.audit([["aaaa0001"], ["bbbb0001"]], 1, power_ons=2, resets=0, seen=["aaaa0001", "bbbb0001"])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("restarted 1 time(s) (device-stderr.log), the session caused 0", problems[0])

    def test_a_hidden_reboot_before_a_planned_reset(self):
        # v1: two restarts where one was asked for, and a boot the client never saw.
        problems = self.audit([["aaaa0001", "044872f1", "aaaa0003"]], 2, power_ons=1, resets=1, seen=["aaaa0001", "aaaa0003"])
        self.assertEqual(len(problems), 2, problems)
        self.assertTrue(any("044872f1" in p for p in problems), problems)

    def test_fewer_boots_than_the_session_made_is_a_problem_too(self):
        problems = self.audit([["aaaa0001"]], 0, power_ons=2, resets=0, seen=["aaaa0001"])
        self.assertEqual(problems, ["1 boot(s) in the serial logs, the session made 2"])

    def test_no_logs_and_no_power_on(self):
        self.assertEqual(self.audit([], 0, power_ons=0, resets=0), [])

    def test_a_session_counts_the_resets_it_caused(self):
        from session import Session
        s = Session.__new__(Session)
        s.dir = session_folder([["aaaa0001", "aaaa0002", "aaaa0003"]], 2)
        s.dev = types.SimpleNamespace(power_ons=1)
        s.clients = [types.SimpleNamespace(boots_seen=["aaaa0001", "aaaa0002", "aaaa0003"])]
        s.resets_caused = 2
        s.close_problems = []
        self.assertEqual(s.boot_audit(), [])
        s.resets_caused = 1
        self.assertTrue(s.boot_audit())
        s.resets_caused = 2
        s.close_problems = ["no hello before the session closed: Timeout"]
        self.assertEqual(s.boot_audit(), ["no hello before the session closed: Timeout"])


class CloseConfirms(unittest.TestCase):
    """close(): a hello before the port closes; a device that can't answer it is a problem of
    the session (its cases fail), not a silent close."""

    def session(self, resync):
        from protocol import Timeout
        s = Session.__new__(Session)
        s.closed, s.proxy, s.close_problems = False, False, []
        s.c = types.SimpleNamespace(resync=resync)
        calls = []
        s.dev = types.SimpleNamespace(proc=object(), alive=lambda: True, power_off=lambda how: calls.append(how),
                                      close=lambda: None)
        s.end_boot = lambda: calls.append("end_boot")
        s.Timeout, s.calls = Timeout, calls
        return s

    def test_a_device_that_answers_closes_cleanly(self):
        asked = []
        s = self.session(lambda timeout: asked.append(timeout) or {"boot": "aaaa0001"})
        s.close()
        self.assertEqual((len(asked), s.close_problems, s.calls), (1, [], ["end", "end_boot"]))

    def test_a_device_that_doesnt_answer_is_a_problem(self):
        from protocol import Timeout

        def silent(timeout):
            raise Timeout("no complete line before the deadline")
        s = self.session(silent)
        s.close()
        self.assertEqual(s.calls, ["end", "end_boot"])
        self.assertEqual(len(s.close_problems), 1)
        self.assertIn("no hello before the session closed: Timeout", s.close_problems[0])


class SceneNumber(unittest.TestCase):
    def test_a_scene_gives_its_number(self):
        self.assertEqual(stagec.scene_number({"screen": "scene", "role": "r1", "scene": "s012"}, "x"), 12)

    def test_an_error_screen_is_a_diagnosed_failure_of_the_case_not_a_value_error(self):
        # A load that landed on the error screen: scene "-". Before: int('') raised ValueError
        # and every case of the session lost its own diagnosis.
        c = results.Case("stagec.c3a.r1-three-saves")
        c.t0 = 0.0  # as Run.case sets it
        state = {"screen": "error", "role": "-", "scene": "-", "error": "r1.tpk:\\x20needs\\x20a\\x20newer\\x20engine"}
        with self.assertRaises(stagec.NotAScene) as cm:
            stagec.scene_number(state, "after loading r1", c)
        self.assertIn("after loading r1: the device isn't on a scene", str(cm.exception))
        self.assertIn("screen=error", str(cm.exception))
        run = stagec.Run.__new__(stagec.Run)
        stagec.fail_not_a_scene(run, cm.exception)
        self.assertEqual(c.result, "fail")
        self.assertIn("screen=error", c.detail)

    def test_a_scene_screen_without_a_scene_number_is_not_a_scene(self):
        with self.assertRaises(stagec.NotAScene):
            stagec.scene_number({"screen": "scene", "scene": "-"}, "x")
        with self.assertRaises(stagec.NotAScene):
            stagec.scene_number({"screen": "roles", "scene": "s001"}, "x")


class Finalize(unittest.TestCase):
    def test_a_passing_case_on_the_toml_reader_fails_in_the_d2_suite(self):
        c = case("stagec.c1", FakeSession("toml"))
        run_with(c).finalize_backend()
        self.assertEqual(c.result, "fail")
        self.assertEqual(c.observations["backend"], "toml")
        self.assertEqual(c.observations["backend_expected"], "d2")
        self.assertIn("backend toml", c.detail)

    def test_mixed_and_none_fail_too(self):
        for shown in ("mixed", "none"):
            c = case("x", FakeSession(shown))
            run_with(c).finalize_backend()
            self.assertEqual(c.result, "fail", shown)

    def test_info_xfail_and_skip_cannot_hide_it(self):
        for result in ("info", "xfail", "skip"):
            c = case("x", FakeSession("toml"), result=result)
            run_with(c).finalize_backend()
            self.assertEqual(c.result, "fail", result)

    def test_the_right_backend_passes_and_records_the_fixture(self):
        c = case("x", FakeSession("d2"))
        run_with(c).finalize_backend()
        self.assertEqual(c.result, "pass")
        self.assertEqual((c.observations["backend"], c.observations["fixture"]), ("d2", "stagec:0123"))

    def test_a_control_expects_its_own_session_backend(self):
        c = case("d2.control.toml-build", FakeSession("toml", expect="toml"))
        run_with(c).finalize_backend()
        self.assertEqual(c.result, "pass")
        self.assertEqual(c.observations["backend_expected"], "toml")

    def test_the_evidence_wins_over_an_explicit_expectation(self):
        c = case("x", FakeSession("toml", expect="toml"), expect="d2")
        run_with(c).finalize_backend()
        self.assertEqual(c.result, "fail")

    def test_errors_stay_errors(self):
        c = case("x", FakeSession("none"), result="error")
        run_with(c).finalize_backend()
        self.assertEqual(c.result, "error")
        self.assertEqual(c.observations["backend"], "none")

    def test_a_case_without_a_session_must_bring_its_own(self):
        bare = case("reference.x", None)
        own = case("env.fixture", None, observed="d2")
        run_with(bare, own).finalize_backend()
        self.assertEqual(bare.result, "fail")
        self.assertEqual(own.result, "pass")

    def test_the_toml_suite_is_guarded_the_same_way(self):
        c = case("x", FakeSession("d2", expect="toml"))
        run_with(c, suite="toml").finalize_backend()
        self.assertEqual(c.result, "fail")

    def test_a_hand_over_records_both_builds_in_order(self):
        c = case("d2.saves.x", None, expect="toml+d2")
        c.sessions = [FakeSession("toml", expect="toml"), FakeSession("d2", expect="d2")]
        run_with(c).finalize_backend()
        self.assertEqual(c.result, "pass")
        self.assertEqual((c.observations["backend"], c.observations["backend_expected"]), ("toml+d2", "toml+d2"))
        self.assertEqual(c.observations["fixture"], "stagec:0123")

    def test_a_hand_over_whose_reader_read_toml_fails(self):
        c = case("d2.saves.x", None, expect="toml+d2")
        c.sessions = [FakeSession("toml", expect="toml"), FakeSession("toml", expect="d2")]
        run_with(c).finalize_backend()
        self.assertEqual(c.result, "fail")
        self.assertEqual(c.observations["backend"], "toml")

    def test_several_sessions_of_one_build(self):
        c = case("d2.parity.x", None, expect="toml")
        c.sessions = [FakeSession("toml", expect="toml"), FakeSession("mixed", expect="toml")]
        run_with(c).finalize_backend()
        self.assertEqual(c.result, "fail")
        self.assertEqual(c.observations["backend"], "toml+mixed")

    def test_join(self):
        self.assertEqual(stagec.join_backends(["d2", "d2"]), "d2")
        self.assertEqual(stagec.join_backends(["toml", "d2"]), "toml+d2")
        self.assertEqual(stagec.join_backends([]), "none")


class PointCheck(unittest.TestCase):
    """Session.compare: at every compared point, this boot's role reader is the expected one
    (or none yet)."""

    def compare(self, expect, pkg, toml):
        from test_checks import native_look, StubTwin  # noqa: PLC0415
        pixels = [(i * 977) & 0xFFFF for i in range(24)]
        look = native_look(pixels)
        look["native"].update({"pkg_opens": str(pkg), "toml_opens": str(toml)})
        from protocol import fnv1a64  # noqa: PLC0415
        ref = {"frameHash": fnv1a64(pixels), "screenText": "\n".join(look["rows"]) + "\n", "png": None,
               "snapshot": {"screen": "scene", "roleId": "r1", "sceneId": "s000", "flags": [], "items": []}}
        s = Session.__new__(Session)
        s.run = types.SimpleNamespace(out=tempfile.mkdtemp())
        s.name, s.looks, s.twin, s.expect = "t", {"p": look}, StubTwin({"p": ref}), expect
        c = results.Case("x")
        s.compare(c, ["p"])
        return c.finish()

    def test_d2_point_reading_toml_fails(self):
        c = self.compare("d2", 1, 1)
        self.assertEqual(c.result, "fail")
        self.assertIn("read roles as mixed", c.detail)
        self.assertEqual(self.compare("d2", 0, 1).result, "fail")

    def test_d2_point_reading_packages_or_nothing_passes(self):
        self.assertEqual(self.compare("d2", 2, 0).result, "pass")
        self.assertEqual(self.compare("d2", 0, 0).result, "pass")

    def test_toml_point_reading_packages_fails(self):
        self.assertEqual(self.compare("toml", 1, 0).result, "fail")
        self.assertEqual(self.compare("toml", 0, 3).result, "pass")


def script(directory, name, body):
    path = os.path.join(directory, name)
    with open(path, "w") as f:
        f.write(f"#!{sys.executable}\n" + textwrap.dedent(body))
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)
    return path


class References(unittest.TestCase):
    def test_an_oracle_reading_the_wrong_form_stops_the_session(self):
        with tempfile.TemporaryDirectory() as d:
            oracle = script(d, "oracle", """
                import json, sys
                print(json.dumps({"version": 1, "compiledRoles": "--compiled" in sys.argv, "segments": []}))
            """)
            t = Twin(oracle, oracle, d, os.path.join(d, "twin"), compiled=True)
            t._oracle(d, [], d)
            self.assertEqual(t.readers, {"compiled"})
            lying = script(d, "lying", """
                import json
                print(json.dumps({"version": 1, "compiledRoles": False, "segments": []}))
            """)
            t.oracle = lying
            with self.assertRaises(RuntimeError):
                t._oracle(d, [], d)
            toml = Twin(lying, lying, d, os.path.join(d, "twin2"), compiled=False)
            toml._oracle(d, [], d)
            self.assertEqual(toml.readers, {"toml"})


    def test_a_headless_playing_the_wrong_form_stops_the_session(self):
        import pngio  # noqa: PLC0415
        with tempfile.TemporaryDirectory() as d:
            png = os.path.join(d, "frame.png")
            pngio.write_rgb565(png, 2, 1, [0, 0])
            oracle = script(d, "oracle", """
                import json, sys
                n = sys.argv.count("--segment")
                print(json.dumps({"version": 1, "compiledRoles": "--compiled" in sys.argv,
                                  "segments": [{"frameHash": "0"}] * n}))
            """)

            def headless(name, says):
                return script(d, name, f"""
                    import json, shutil, sys
                    shutil.copyfile({png!r}, sys.argv[sys.argv.index("--screenshot") + 1])
                    print(json.dumps({{"compiled": {says}}}))
                """)

            t = Twin(oracle, headless("honest", '"--compiled" in sys.argv'), d, os.path.join(d, "twin"), compiled=True)
            t.keys("key enter")
            t.end_boot()
            self.assertEqual(t.readers, {"compiled", "headless-compiled"})
            t = Twin(oracle, headless("lying", "False"), d, os.path.join(d, "twin2"), compiled=True)
            t.keys("key enter")
            with self.assertRaises(RuntimeError):
                t.end_boot()


class SeedSaves(unittest.TestCase):
    def session(self, d):
        s = Session.__new__(Session)
        s.card = os.path.join(d, "card")
        s.twin = types.SimpleNamespace(snap=os.path.join(d, "snap"), headless_saves=os.path.join(d, "hs"))
        s.hellos = []
        return s

    def test_the_saves_go_on_the_card_and_in_both_references(self):
        with tempfile.TemporaryDirectory() as d:
            s = self.session(d)
            s.seed_saves({"adv/slot0/r1.sav": b"x"})
            for root in (os.path.join(d, "card", "tandem", "saves"), os.path.join(d, "snap"), os.path.join(d, "hs")):
                with open(os.path.join(root, "adv", "slot0", "r1.sav"), "rb") as f:
                    self.assertEqual(f.read(), b"x")

    def test_after_the_first_boot_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            s = self.session(d)
            s.hellos = [{"boot": "1"}]
            with self.assertRaises(RuntimeError):
                s.seed_saves({"adv/slot0/r1.sav": b"x"})
            self.assertFalse(os.path.exists(os.path.join(d, "card")))


class Compile(unittest.TestCase):
    def fake_headless(self, d, extra_file=None, wrong_sha=False):
        return script(d, "headless", f"""
            import hashlib, json, os, sys
            a = dict(zip(sys.argv[2::2], sys.argv[3::2]))
            out = os.path.join(a["--out"], a["--adventure"])
            os.makedirs(out)
            open(os.path.join(out, "adventure.toml"), "w").write("id = 'a'")
            data = b"TPK"
            open(os.path.join(out, "r1.tpk"), "wb").write(data)
            if {extra_file!r}:
                open(os.path.join(out, {extra_file!r}), "w").write("x")
            sha = "0" * 64 if {wrong_sha!r} else hashlib.sha256(data).hexdigest()
            print(json.dumps({{"ok": True, "adventureSha256": "ab", "roles": [{{"role": "r1", "package": "r1.tpk",
                              "packageSha256": sha, "sourceSha256": "cd", "packageBytes": 3}}]}}))
        """)

    def source(self, d):
        os.makedirs(os.path.join(d, "src", "a"))
        return os.path.join(d, "src")

    def test_stages_and_reports(self):
        with tempfile.TemporaryDirectory() as d:
            reps = backend.compile_root(self.fake_headless(d), self.source(d), os.path.join(d, "out"))
            self.assertEqual(reps["a"]["roles"][0]["package"], "r1.tpk")

    def test_a_role_toml_on_the_compiled_card_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(RuntimeError):
                backend.compile_root(self.fake_headless(d, extra_file="r1.toml"), self.source(d),
                                     os.path.join(d, "out"))

    def test_a_package_that_isnt_what_compile_reported_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(RuntimeError):
                backend.compile_root(self.fake_headless(d, wrong_sha=True), self.source(d), os.path.join(d, "out"))

    def test_mixed_root_has_both_forms(self):
        with tempfile.TemporaryDirectory() as d:
            src = self.source(d)
            open(os.path.join(src, "a", "r1.toml"), "w").write("x")
            backend.compile_root(self.fake_headless(d), src, os.path.join(d, "out"))
            mixed = backend.mixed_root(src, os.path.join(d, "out"), os.path.join(d, "mixed"))
            self.assertEqual(sorted(os.listdir(os.path.join(mixed, "a"))), ["r1.toml", "r1.tpk"])


class Cli(unittest.TestCase):
    def test_d2_needs_the_control_build(self):
        import subprocess  # noqa: PLC0415
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "content", "example"))
            r = subprocess.run([sys.executable, "-B", os.path.join(os.path.dirname(stagec.__file__), "stagec.py"), "run",
                                "--backend", "d2", "--native", sys.executable, "--headless", sys.executable,
                                "--oracle", sys.executable, "--content", os.path.join(d, "content"),
                                "--out", os.path.join(d, "out")], capture_output=True, text=True, timeout=60)
            self.assertEqual(r.returncode, 2)
            self.assertIn("--control-native", r.stderr)


if __name__ == "__main__":
    unittest.main()

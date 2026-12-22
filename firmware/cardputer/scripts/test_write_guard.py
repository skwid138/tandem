#!/usr/bin/env python3
"""Tests for write_guard.py, on synthetic images, reports and device records.

    python3 -I firmware/cardputer/scripts/test_write_guard.py
"""

import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import image_check  # noqa: E402
import test_image_check as images  # noqa: E402  (its synthetic image builders)
import write_guard  # noqa: E402

BUDGET = 0x200000
COMMIT = "1a2b3c4"
FULL_COMMIT = COMMIT + "d5e6f708192a3b4c5d6e7f8091a2b3c4d"  # 40 hex digits
MAC = "02:00:00:00:00:01"
OTHER_MAC = "02:00:00:00:00:02"
TEST_STRINGS = (b"[tandem] test ", b"@tandem")
# Only the diagnostics builds hold these (src/main.cpp, src/diag.cpp), pinned
# here as literals so a change to the guard's list shows.
DIAGNOSTICS_STRINGS = (b"Diagnostics: press keys", b"/selftest.sav")
PLAYER_FLAG = "--allow-diagnostics-for-player"


def app(version=f"0.1.0+g{COMMIT}", strings=(), payload=0x9000):
    """A synthetic app image that the image gate's image checks pass, holding
    the version string (a C string, as version.py's is) and other strings."""
    image = bytearray(images.make_image(payload=payload))
    blob = b"".join(s + b"\0" for s in (version.encode(), *strings))
    image[0x400 : 0x400 + len(blob)] = blob
    return images.reseal(bytes(image))


def test_app(version=f"0.1.0-test+g{COMMIT}", **kwargs):
    return app(version=version, strings=TEST_STRINGS, **kwargs)


def report(image, test_build=False, env=None):
    """The report post_build.py writes for an image (its image-only parts),
    naming the env that built it: the game's, or the test build's."""
    facts, failures = image_check.check_image(image, BUDGET)
    hooks, hook_failures = image_check.audit_image_hooks(image, test_build)
    return {
        "version": 1,
        "test_build": test_build,
        "env": env or ("cardputer-test" if test_build else "cardputer"),
        "image": facts,
        "test_hooks": {"test_build": test_build, **hooks},
        "failures": failures + hook_failures,
    }


def legacy(rep):
    """The report an image gate older than the test build writes: no
    test_build, no test_hooks, no env."""
    for key in ("test_build", "test_hooks", "env"):
        del rep[key]
    return rep


def merged(app_image, boot_extra=b""):
    """A merged image laid out as esptool merge-bin makes the runbook's: a
    bootloader at 0x0, the partition table at 0x8000, otadata at 0xE000, the
    app at 0x10000, 0xFF in every gap, nothing after the app."""
    out = bytearray(b"\xff" * 0x10000)
    boot = bytes([0xE9, 3, 2, 0x3F]) + bytes(28) + boot_extra
    out[: len(boot)] = boot
    entry = b"\xaa\x50\x00\x00" + (0x10000).to_bytes(4, "little") + (0x330000).to_bytes(4, "little")
    out[0x8000 : 0x8020] = entry + b"app0".ljust(16, b"\0") + bytes(4)
    out[0xE000 : 0xE020] = bytes(32)
    return bytes(out) + app_image


RELEASE = app()
TEST = test_app()
D2 = app(version=f"0.1.0-d2+g{COMMIT}")
DIAG = app(strings=DIAGNOSTICS_STRINGS)
D2_DIAG = app(version=f"0.1.0-d2+g{COMMIT}", strings=DIAGNOSTICS_STRINGS)


class GuardCase(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = tmp.name

    def path(self, name, content):
        path = os.path.join(self.dir, name)
        with open(path, "wb") as f:
            f.write(content if isinstance(content, bytes) else content.encode())
        return path

    def target(self, mac=MAC):
        return self.path("target.json", json.dumps({"version": 1, "command": "identify", "ok": True, "mac": mac}))

    def designated(self, *macs):
        return self.path("test-devices.txt", "# designated test devices\n" + "".join(m + "\n" for m in macs))

    def records(self):
        """The device gate's target record and the owner's list, the target on it."""
        return {"target": self.target(MAC), "devices": self.designated(MAC)}

    def records_for(self, role):
        """The records --role designated-test needs, whatever the image; none for a player."""
        return self.records() if role == "designated-test" else {}

    def guard(self, image, rep, role="player", revision=COMMIT, target=None, devices=None, extra=()):
        """(exit code, JSON result, stderr) for one run of the guard's command line."""
        image_path = image if isinstance(image, str) else self.path("image.bin", image)
        if isinstance(rep, dict):
            rep = json.dumps(rep, indent=2)
        report_path = rep if isinstance(rep, str) and os.path.isabs(rep) else self.path("image-check.json", rep)
        argv = ["--image", image_path, "--report", report_path, "--revision", revision, "--role", role]
        if target is not None:
            argv += ["--target", target]
        if devices is not None:
            argv += ["--test-devices", devices]
        argv += list(extra)
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                code = write_guard.main(argv)
            except Exception as e:  # noqa: BLE001  a crash stops a chain, but answers nothing
                self.fail(f"the guard crashed instead of answering: {type(e).__name__}: {e}")
        return code, json.loads(out.getvalue()), err.getvalue()

    def run_script(self, argv, timeout=20):
        """(exit code, JSON result) of the script in its own process; a hang fails the test."""
        script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "write_guard.py")
        try:
            done = subprocess.run([sys.executable, "-I", "-B", script, *argv], capture_output=True, text=True,
                                  cwd=self.dir, timeout=timeout)
        except subprocess.TimeoutExpired:
            self.fail(f"the guard hung: {argv}")
        return done.returncode, json.loads(done.stdout)

    def assertEligible(self, *args, **kwargs):
        code, result, err = self.guard(*args, **kwargs)
        self.assertEqual((code, result["ok"], result["refusals"]), (0, True, []), err)
        return result

    def assertRefused(self, needle, *args, **kwargs):
        code, result, err = self.guard(*args, **kwargs)
        self.assertEqual((code, result["ok"]), (1, False), err)
        self.assertTrue(any(needle in r for r in result["refusals"]), (needle, result["refusals"]))
        self.assertIn("REFUSED: ", err)
        return result


class ReleaseImages(GuardCase):
    def test_release_app_is_eligible_for_every_role(self):
        for role in ("player", "designated-test"):
            with self.subTest(role=role):
                result = self.assertEligible(RELEASE, report(RELEASE), role=role, **self.records_for(role))
                self.assertEqual(result["classification"], "release")
                self.assertEqual(result["firmware_version"], f"0.1.0+g{COMMIT}")
                self.assertEqual(result["write"]["kind"], "app")
                self.assertEqual(result["write"]["sha256"], report(RELEASE)["image"]["sha256"])

    def test_release_merged_image_is_eligible_and_both_digests_are_recorded(self):
        image = merged(RELEASE)
        rep = json.dumps(report(RELEASE))
        result = self.assertEligible(image, rep)
        self.assertEqual(result["write"]["kind"], "merged")
        self.assertEqual(result["write"]["sha256"], write_guard.sha256(image))
        self.assertEqual(result["app"], {"offset": 0x10000, "size": len(RELEASE), "sha256": write_guard.sha256(RELEASE)})
        self.assertEqual(result["report"]["sha256"], write_guard.sha256(rep.encode()))

    def test_the_file_names_do_not_matter(self):
        path = self.path("tandem-test.bin", RELEASE)
        self.assertEligible(path, self.path("tandem-test.json", json.dumps(report(RELEASE))))

    def test_the_reports_env_is_named(self):
        result = self.assertEligible(D2, report(D2, env="cardputer-d2"))
        self.assertEqual((result.get("env"), result.get("env_class")), ("cardputer-d2", "game"))
        self.assertIs(result.get("allow_diagnostics_for_player"), False)
        self.assertNotIn("exception", result)

    def test_a_release_image_needs_no_designation(self):
        self.assertEligible(RELEASE, report(RELEASE), target=self.target(OTHER_MAC), devices=self.designated(MAC))


class TestImages(GuardCase):
    def test_a_test_image_is_never_eligible_for_a_players_device(self):
        for image in (TEST, merged(TEST)):
            with self.subTest(kind=len(image) > len(TEST)):
                self.assertRefused("may go to a player's device", image, report(TEST, test_build=True))
                # not even with the designated device's own records
                self.assertRefused(
                    "may go to a player's device",
                    image,
                    report(TEST, test_build=True),
                    target=self.target(MAC),
                    devices=self.designated(MAC),
                )

    def test_a_test_image_goes_only_to_a_designated_device_on_the_owners_list(self):
        rep = report(TEST, test_build=True)
        self.assertRefused("needs the target record", TEST, rep, role="designated-test")
        self.assertRefused("not on the owner's list", TEST, rep, role="designated-test",
                           target=self.target(OTHER_MAC), devices=self.designated(MAC))
        self.assertRefused("not on the owner's list", TEST, rep, role="designated-test",
                           target=self.target(MAC), devices=self.designated())
        result = self.assertEligible(merged(TEST), rep, role="designated-test",
                                     target=self.target(MAC), devices=self.designated(OTHER_MAC, MAC))
        self.assertEqual(result["classification"], "test")
        self.assertEqual((result["mac"], result["target_on_test_list"]), (MAC, True))

    def test_a_test_image_is_never_eligible_as_an_app_image(self):
        # An app image goes on a card, and a card is tied to no device: Launcher
        # installs from it on whichever device it is put into.
        rep = report(TEST, test_build=True)
        for role in ("designated-test", "player"):
            with self.subTest(role=role):
                self.assertRefused("never written as an app image", TEST, rep, role=role,
                                   target=self.target(MAC), devices=self.designated(MAC))

    def test_a_release_app_under_a_test_report_gets_no_test_image_advice(self):
        # The bytes hold no marker: the report and the image disagree, and that
        # is the refusal; writing "the merged image" of it would be wrong advice.
        rep = report(RELEASE, test_build=True, env="cardputer-test")
        result = self.assertRefused("the app lacks its markers", RELEASE, rep, role="designated-test",
                                    target=self.target(MAC), devices=self.designated(MAC))
        self.assertFalse(any("never written as an app image" in r for r in result["refusals"]), result["refusals"])

    def test_a_renamed_test_image_is_still_a_test_image(self):
        path = self.path("firmware.bin", TEST)
        self.assertRefused("may go to a player's device", path, self.path("release.json", json.dumps(report(TEST, test_build=True))))

    def test_each_marker_alone_makes_a_test_image(self):
        # A report that says release over them (one written by a gate that
        # missed them, or edited) never lets them through: the guard reads
        # the bytes itself.
        for name, image in (
            ("protocol prefix", app(strings=(b"[tandem] test ",))),
            ("command prefix", app(strings=(b"@tandem",))),
            ("test version", app(strings=(f"0.1.0-test+g{COMMIT}".encode(),))),
            ("test version alone", app(version=f"0.1.0-test+g{COMMIT}")),
        ):
            with self.subTest(marker=name):
                rep = report(image)
                rep["failures"] = []
                result = self.assertRefused("may go to a player's device", image, rep)
                self.assertEqual(result["classification"], "test")
                self.assertTrue(any("holds the test build's markers" in r for r in result["refusals"]))

    def test_markers_anywhere_in_a_merged_image_count(self):
        rep = report(RELEASE)
        self.assertRefused("may go to a player's device", merged(RELEASE, boot_extra=b"@tandem\0"), rep)
        self.assertRefused("may go to a player's device", merged(RELEASE) + TEST, rep)


class Policy(GuardCase):
    """The owner's policy, by the env that built the image: the game
    (cardputer, cardputer-d2) for any device; a diagnostics build for a
    player's device only by exceptional approval; the test build never for
    a player's device; an env the guard doesn't know, for no device."""

    def test_role_by_env(self):
        exception = "exceptional approval"
        cases = [
            # env, image, role, flag given, exit code, refusal needle
            ("cardputer", RELEASE, "player", False, 0, None),
            ("cardputer", RELEASE, "designated-test", False, 0, None),
            ("cardputer-d2", D2, "player", False, 0, None),
            ("cardputer-d2", D2, "designated-test", False, 0, None),
            ("cardputer-diag", DIAG, "player", False, 1, exception),
            ("cardputer-diag", DIAG, "player", True, 0, None),
            ("cardputer-diag", DIAG, "designated-test", False, 0, None),
            ("cardputer-d2-diag", D2_DIAG, "player", False, 1, exception),
            ("cardputer-d2-diag", D2_DIAG, "player", True, 0, None),
            ("cardputer-d2-diag", D2_DIAG, "designated-test", False, 0, None),
            ("cardputer-test", TEST, "player", False, 1, "no test image may go to a player's device"),
            ("cardputer-test", TEST, "player", True, 1, "no test image may go to a player's device"),
            ("cardputer-test", TEST, "designated-test", False, 0, None),
        ]
        for env, image, role, flag, code, needle in cases:
            for kind, written in (("app", image), ("merged", merged(image))):
                if env == "cardputer-test" and kind == "app":
                    continue  # never eligible as an app image (TestImages)
                with self.subTest(env=env, role=role, flag=flag, kind=kind):
                    records = self.records_for(role)
                    rep = report(image, test_build=env == "cardputer-test", env=env)
                    extra = (PLAYER_FLAG,) if flag else ()
                    got, result, err = self.guard(written, rep, role=role, extra=extra, **records)
                    self.assertEqual((got, result["ok"]), (code, code == 0), result["refusals"])
                    self.assertEqual(result.get("env"), env)
                    self.assertIs(result.get("allow_diagnostics_for_player"), flag)
                    if needle:
                        self.assertTrue(any(needle in r for r in result["refusals"]), result["refusals"])
                    by_exception = code == 0 and role == "player" and "diag" in env
                    self.assertEqual("exception" in result, by_exception, result)
                    self.assertEqual("OK BY EXCEPTION" in err, by_exception, err)

    def test_the_designated_test_role_is_bound_to_the_device_records_for_every_image(self):
        # The role is evidence, not a word: otherwise one wrong word on the
        # command line takes a diagnostics build to a player's device without
        # the owner's exceptional approval.
        for env, image in (("cardputer", RELEASE), ("cardputer-d2", D2), ("cardputer-diag", DIAG),
                           ("cardputer-d2-diag", D2_DIAG), ("cardputer-test", TEST)):
            written = merged(image)
            rep = report(image, test_build=env == "cardputer-test", env=env)
            with self.subTest(env=env, records="none"):
                self.assertRefused("needs the target record", written, rep, role="designated-test")
            with self.subTest(env=env, records="target not listed"):
                self.assertRefused("not on the owner's list", written, rep, role="designated-test",
                                   target=self.target(OTHER_MAC), devices=self.designated(MAC))
            with self.subTest(env=env, records="listed"):
                result = self.assertEligible(written, rep, role="designated-test", **self.records())
                self.assertEqual((result["mac"], result["target_on_test_list"]), (MAC, True))

    def test_a_player_role_needs_no_device_records(self):
        self.assertEligible(merged(RELEASE), report(RELEASE, env="cardputer"), role="player")

    def test_the_exception_says_so(self):
        argv = ["--image", self.path("d.bin", merged(DIAG)), "--report",
                self.path("d.json", json.dumps(report(DIAG, env="cardputer-diag"))),
                "--revision", COMMIT, "--role", "player", PLAYER_FLAG]
        script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "write_guard.py")
        done = subprocess.run([sys.executable, "-I", "-B", script, *argv], capture_output=True, text=True,
                              cwd=self.dir, timeout=20)
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads(done.stdout)
        self.assertIn("diagnostics build", result["exception"])
        self.assertIn(PLAYER_FLAG, result["exception"])
        self.assertIn("write_guard: OK BY EXCEPTION", done.stderr)
        self.assertIn("cardputer-diag", done.stderr)

    def test_an_env_the_guard_does_not_know_goes_to_no_device(self):
        for env in (KeyError, None, "", "cardputer-foo", "Cardputer", "cardputer\n", " cardputer", 1, ["cardputer"]):
            for role, flag in (("player", False), ("player", True), ("designated-test", False)):
                for image, test_build in ((RELEASE, False), (DIAG, False), (merged(TEST), True)):
                    with self.subTest(env=env, role=role, flag=flag, test_build=test_build):
                        rep = report(TEST if test_build else image, test_build)
                        if env is KeyError:
                            del rep["env"]
                        else:
                            rep["env"] = env
                        needle = "names no env" if env is KeyError else "none the guard knows"
                        result = self.assertRefused(needle, image, rep, role=role,
                                                    extra=(PLAYER_FLAG,) if flag else (), **self.records())
                        self.assertIsNone(result["env_class"])
                        self.assertNotIn("exception", result)
                        # shown as the report gives it, so the JSON says what was refused
                        self.assertEqual(result.get("env", KeyError), env)

    def test_a_report_can_not_move_a_diagnostics_image_into_the_game(self):
        # A report naming the game over bytes that hold the diagnostics build's
        # strings: one of the two is wrong, whatever the role or the flag.
        one, other = DIAGNOSTICS_STRINGS
        for name, image, rep_of in (
            ("diag", DIAG, DIAG),
            ("d2 diag", D2_DIAG, D2_DIAG),
            ("merged diag", merged(DIAG), DIAG),
            ("the key screen's title alone", app(strings=(one,)), None),
            ("the self-test file alone", app(strings=(other,)), None),
            ("in a merged image's bootloader", merged(RELEASE, boot_extra=other + b"\0"), RELEASE),
        ):
            for env in ("cardputer", "cardputer-d2"):
                for role, flag in (("player", False), ("player", True), ("designated-test", False)):
                    with self.subTest(image=name, env=env, role=role, flag=flag):
                        self.assertRefused("holds the diagnostics build's strings", image,
                                           report(rep_of or image, env=env), role=role,
                                           extra=(PLAYER_FLAG,) if flag else (), **self.records_for(role))

    def test_a_diagnostics_report_needs_the_diagnostics_strings(self):
        # And the other way: a report naming a diagnostics build over an app
        # without all its strings is wrong too, so a reworded string shows
        # here instead of leaving a mislabelled image unchecked.
        one, other = DIAGNOSTICS_STRINGS
        in_boot = merged(RELEASE, boot_extra=one + b"\0" + other + b"\0")
        for name, image, rep_of in (("none", RELEASE, None), ("d2, none", D2, None),
                                    ("only one", app(strings=(one,)), None),
                                    ("only the other", app(strings=(other,)), None),
                                    ("both, but in the bootloader, not the app", in_boot, RELEASE)):
            for env in ("cardputer-diag", "cardputer-d2-diag"):
                for role, flag in (("player", True), ("designated-test", False)):
                    with self.subTest(image=name, env=env, role=role):
                        self.assertRefused("lacks the diagnostics build's strings", image,
                                           report(rep_of or image, env=env), role=role,
                                           extra=(PLAYER_FLAG,) if flag else (), **self.records_for(role))

    def test_the_test_env_and_a_test_image_go_together(self):
        # A release image under a report naming the test build, for any role;
        # and a test image under a report naming the game, even for the
        # designated device with its records.
        for role in write_guard.ROLES:
            with self.subTest(role=role):
                self.assertRefused("names env cardputer-test, but the image is a release image", RELEASE,
                                   report(RELEASE, env="cardputer-test"), role=role, **self.records())
        for env in ("cardputer", "cardputer-d2", "cardputer-diag"):
            with self.subTest(env=env):
                self.assertRefused(f"names env {env}, but the image is a test image", merged(TEST),
                                   report(TEST, test_build=True, env=env), role="designated-test", **self.records())

    def test_the_legacy_path_needs_the_env_stated(self):
        # A build whose own gate predates the test build: its report is
        # refused, and the re-check by hand with this checkout's
        # image_check.py --json is the way through, with --env saying which
        # build it is. The guard checks that statement against the bytes.
        clean_map = images.CommandLine.full_map(None)
        nm = self.path("nm.txt", images.SENTINELS)
        cref = self.path("firmware.map", clean_map)

        def recheck(image, *extra):
            path = self.path("firmware.bin", image)
            out = io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
                code = image_check.main([path, "--map", cref, "--nm-output", nm, "--json", *extra])
            self.assertEqual(code, 0, out.getvalue())
            return out.getvalue()

        self.assertRefused("legacy report", RELEASE, legacy(report(RELEASE)))
        self.assertRefused("names no env", RELEASE, recheck(RELEASE))
        self.assertEligible(merged(RELEASE), recheck(RELEASE, "--env", "cardputer"))
        self.assertRefused("holds the diagnostics build's strings", DIAG, recheck(DIAG, "--env", "cardputer"))
        self.assertRefused("exceptional approval", DIAG, recheck(DIAG, "--env", "cardputer-diag"))
        self.assertEligible(DIAG, recheck(DIAG, "--env", "cardputer-diag"), role="designated-test", **self.records())


class DiagnosticsStrings(unittest.TestCase):
    """DIAGNOSTICS_STRINGS tell a diagnostics build by its bytes. They are tied to the sources here,
    so rewording one in src/ fails this test instead of silently weakening the check."""

    def test_each_string_is_in_the_diagnostics_sources(self):
        src = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src")
        sources = {}
        for name in sorted(os.listdir(src)):
            if name.endswith((".cpp", ".hpp", ".h")):
                with open(os.path.join(src, name), encoding="utf-8") as f:
                    sources[name] = f.read()
        self.assertEqual(write_guard.DIAGNOSTICS_STRINGS, DIAGNOSTICS_STRINGS)
        for needle in write_guard.DIAGNOSTICS_STRINGS:
            with self.subTest(string=needle):
                text = needle.decode()
                found = [name for name, body in sources.items() if text in body]
                self.assertTrue(found, f"{text!r} is in no file of src/: update DIAGNOSTICS_STRINGS")


class Binding(GuardCase):
    def test_a_report_of_another_image_is_refused(self):
        diag = app(strings=(b"diagnostics",))
        stale = app(version="0.1.0+g9f8e7d6")
        cases = [
            ("test image, release report", TEST, report(RELEASE)),
            ("release image, test report", RELEASE, report(TEST, test_build=True)),
            ("another env's report", RELEASE, report(diag)),
            ("an earlier build's report", RELEASE, report(stale)),
            ("merged test image, release report", merged(TEST), report(RELEASE)),
            ("another app, padded", merged(TEST) + b"\xff" * 16, report(RELEASE)),
        ]
        for name, image, rep in cases:
            with self.subTest(case=name):
                self.assertRefused("the report describes another image", image, rep, role="designated-test",
                                   target=self.target(), devices=self.designated(MAC))

    def test_an_image_that_continues_past_its_app_is_refused_for_that(self):
        # esptool merge-bin --fill-flash-size pads a merged image with 0xFF to
        # the flash size. The report binds only an image that ends with its
        # app, and the refusal names the extra bytes, not another image.
        for name, image, extra in (
            ("merged, 16 B appended", merged(RELEASE) + b"\xff" * 16, 16),
            ("merged, padded to 8 MiB", merged(RELEASE).ljust(write_guard.MAX_BYTES, b"\xff"),
             write_guard.MAX_BYTES - 0x10000 - len(RELEASE)),
            ("app, 1 B appended", RELEASE + b"\0", 1),
        ):
            with self.subTest(case=name):
                result = self.assertRefused(f"continues {extra} B past the app its report describes", image,
                                            report(RELEASE))
                self.assertFalse([r for r in result["refusals"] if "describes another image" in r])

    def test_the_size_is_bound_too(self):
        rep = report(RELEASE)
        rep["image"]["size"] += 1
        self.assertRefused("describes another image", RELEASE, rep)

    def test_report_and_bytes_must_agree_on_the_classification(self):
        rep = report(TEST, test_build=True)
        rep["test_build"] = False
        self.assertRefused("the report says release, but the image holds", TEST, rep)
        rep = report(RELEASE)
        rep["test_build"] = True
        self.assertRefused("the report says test build, but the app lacks", RELEASE, rep,
                           role="designated-test", target=self.target(), devices=self.designated(MAC))


class Revision(GuardCase):
    def test_the_expected_commit_matches_by_prefix(self):
        self.assertEligible(RELEASE, report(RELEASE), revision=FULL_COMMIT)
        longer = app(version="0.1.0+g1a2b3c4d")  # git's --short=7 grows when 7 digits are ambiguous
        self.assertEligible(longer, report(longer), revision=COMMIT)
        self.assertEligible(longer, report(longer), revision=FULL_COMMIT)
        self.assertRefused("not the expected", longer, report(longer), revision="1a2b3c4e")

    def test_another_commit_is_refused(self):
        for revision in ("1a2b3c5", "0a2b3c4", "1a2b3c5" + FULL_COMMIT[7:]):
            with self.subTest(revision=revision):
                self.assertRefused("not the expected", RELEASE, report(RELEASE), revision=revision)

    def test_builds_that_name_no_commit_are_refused(self):
        for version, needle in (
            (f"0.1.0+g{COMMIT}.dirty", "uncommitted changes"),
            ("0.1.0+gunknown", "names no commit"),
        ):
            with self.subTest(version=version):
                image = app(version=version)
                self.assertRefused(needle, image, report(image))

    def test_exactly_one_version_string(self):
        none = app(version="no version here")
        self.assertRefused("found 0", none, report(none))
        two = app(strings=(b"0.1.0+g9f8e7d6",))
        self.assertRefused("found 2", two, report(two))
        twice = app(strings=(f"0.1.0+g{COMMIT}".encode(),))
        self.assertEligible(twice, report(twice))
        # anywhere in the file: a merged image's bytes before the app count
        self.assertRefused("found 2", merged(RELEASE, boot_extra=b"0.1.0+g9f8e7d6\0"), report(RELEASE))


class Reports(GuardCase):
    def test_a_legacy_report_is_refused(self):
        for image, test_build in ((RELEASE, False), (TEST, True)):
            with self.subTest(test_build=test_build):
                rep = legacy(report(image, test_build))
                result = self.assertRefused("legacy report", image, rep)
                self.assertNotEqual(result["classification"], "release")
                said = [r for r in result["refusals"] if "legacy report" in r]
                self.assertIn("image_check.py --map --nm-output --env <env> --json", said[0])

    def test_a_refusal_says_what_the_image_is(self):
        # A legacy report over a release image establishes no class: refused
        # for that, and never called a test image. Over a test image, the
        # bytes' markers make it one, and the test rules say so.
        rep = legacy(report(RELEASE))
        for image in (RELEASE, merged(RELEASE)):
            for role in write_guard.ROLES:
                with self.subTest(merged=image is not RELEASE, role=role):
                    result = self.assertRefused("goes to no device", image, rep, role=role)
                    self.assertEqual(result["classification"], "unknown")
                    self.assertFalse([r for r in result["refusals"] if "test image" in r], result["refusals"])
        rep = legacy(report(TEST, test_build=True))
        result = self.assertRefused("never written as an app image", TEST, rep)
        self.assertEqual(result["classification"], "test")
        self.assertRefused("may go to a player's device", TEST, rep)

    def test_a_report_with_problems_names_no_class_and_no_exception(self):
        # Its problems refuse it already. The JSON, kept as the write's evidence, must not then
        # call the image a release or carry the exception that only an admitted image has.
        for problem, edit in (("failures listed", {"failures": ["synthetic failure"]}), ("version 2", {"version": 2})):
            for env, image in (("cardputer", RELEASE), ("cardputer-diag", DIAG)):
                for role, flag in (("player", False), ("player", True), ("designated-test", False)):
                    with self.subTest(problem=problem, env=env, role=role, flag=flag):
                        result = self.assertRefused("goes to no device", image, {**report(image, env=env), **edit},
                                                    role=role, extra=(PLAYER_FLAG,) if flag else (),
                                                    **self.records_for(role))
                        self.assertEqual(result["classification"], "unknown")
                        self.assertNotIn("exception", result)

    def test_malformed_reports_are_refused(self):
        good = report(RELEASE)
        text = json.dumps(good, indent=2)

        def edited(**changes):
            rep = json.loads(text)
            for key, value in changes.items():
                if value is KeyError:
                    del rep[key]
                else:
                    rep[key] = value
            return json.dumps(rep)

        def image_edited(key, value):
            rep = json.loads(text)
            if value is KeyError:
                del rep["image"][key]
            else:
                rep["image"][key] = value
            return json.dumps(rep)

        cases = [
            ("empty", "", "not valid JSON"),
            ("not JSON", "image-check: ok", "not valid JSON"),
            ("not UTF-8", b"\xff\xfe{}", "not valid JSON"),
            ("an array", "[]", "not a JSON object"),
            ("version 2", edited(version=2), "not version 1"),
            ("version true", edited(version=True), "not version 1"),
            ("version as text", edited(version="1"), "not version 1"),
            ("no version", edited(version=KeyError), "not version 1"),
            ("test_build null", edited(test_build=None), "not true or false"),
            ("test_build 0", edited(test_build=0), "not true or false"),
            ("test_build as text", edited(test_build="false"), "not true or false"),
            ("no failures list", edited(failures=KeyError), "no failures list"),
            ("failures not a list", edited(failures={}), "no failures list"),
            ("failures listed", edited(failures=["no --map: the map audits did not run"]), "image check failed"),
            ("no image", edited(image=KeyError), "no image SHA-256"),
            ("image not an object", edited(image=[]), "no image SHA-256"),
            ("no sha256", image_edited("sha256", KeyError), "no image SHA-256"),
            ("sha256 upper case", image_edited("sha256", good["image"]["sha256"].upper()), "no image SHA-256"),
            ("sha256 short", image_edited("sha256", good["image"]["sha256"][:63]), "no image SHA-256"),
            ("sha256 and a newline", image_edited("sha256", good["image"]["sha256"] + "\n"), "no image SHA-256"),
            ("nested too deep (RecursionError)", "[" * 400000 + "]" * 400000, "not valid JSON"),
            ("no size", image_edited("size", KeyError), "no image SHA-256"),
            ("size true", image_edited("size", True), "no image SHA-256"),
            ("size as text", image_edited("size", str(len(RELEASE))), "no image SHA-256"),
            ("size 0", image_edited("size", 0), "no image SHA-256"),
            ("test_build twice", text.replace('"test_build": false,', '"test_build": true, "test_build": false,', 1),
             "duplicate key"),
            ("sha256 twice", text.replace('"sha256": "', '"sha256": "' + "0" * 64 + '", "sha256": "', 1), "duplicate key"),
        ]
        for name, rep, needle in cases:
            with self.subTest(case=name):
                self.assertRefused(needle, RELEASE, rep)

    def test_a_truncated_report_is_refused(self):
        text = json.dumps(report(RELEASE), indent=2)
        for cut in range(1, len(text), max(1, len(text) // 40)):
            with self.subTest(cut=cut):
                code, result, _ = self.guard(RELEASE, text[:cut])
                self.assertEqual((code, result["ok"]), (1, False))

    def test_a_missing_report_is_refused(self):
        self.assertRefused("can't be read", RELEASE, os.path.join(self.dir, "absent.json"))
        self.assertRefused("not a regular file", RELEASE, self.dir)


class Images(GuardCase):
    def test_files_that_are_no_image_are_refused(self):
        too_big = self.path("big.bin", RELEASE + b"\xff" * (write_guard.MAX_BYTES - len(RELEASE) + 1))
        no_app = merged(RELEASE)[:0x10000]
        not_an_app = bytearray(merged(RELEASE))
        not_an_app[0x10000] = 0
        no_boot = bytearray(merged(RELEASE))
        no_boot[0] = 0
        cases = [
            ("missing", os.path.join(self.dir, "absent.bin"), "can't be read"),
            ("a folder", self.dir, "not a regular file"),
            ("empty", b"", "no 0xE9 at 0x0"),
            ("not an image", b"\x00" + RELEASE[1:], "no 0xE9 at 0x0"),
            ("over 8 MiB", too_big, "over 8388608 bytes"),
            ("merged, no app", no_app, "no app at 0x10000"),
            ("merged, no bootloader", bytes(no_boot), "no bootloader at 0x0"),
            ("merged, app not an image", bytes(not_an_app), "not an ESP image"),
        ]
        for name, image, needle in cases:
            with self.subTest(case=name):
                self.assertRefused(needle, image, report(RELEASE))

    def test_exactly_8_mib_is_read(self):
        code, result, _ = self.guard(RELEASE + b"\xff" * (write_guard.MAX_BYTES - len(RELEASE)), report(RELEASE))
        self.assertEqual(code, 1)
        self.assertEqual(result["write"]["size"], write_guard.MAX_BYTES)
        self.assertTrue(any("past the app its report describes" in r for r in result["refusals"]), result["refusals"])


class DeviceRecords(GuardCase):
    def test_unreadable_records_are_refusals(self):
        # For a release image too: they were given, so they must be right.
        bad_target = self.path("bad-target.json", json.dumps({"version": 1, "command": "check", "ok": True, "mac": MAC}))
        bad_list = self.path("bad-list.txt", MAC + "\nnot-a-mac\n")
        for name, target, devices, needle in (
            ("target from check, not identify", bad_target, self.designated(MAC), "not a target record written by identify"),
            ("target missing", os.path.join(self.dir, "absent.json"), self.designated(MAC), "cannot read the target record"),
            ("a line that is no MAC", self.target(), bad_list, "not a MAC address"),
            ("list missing", self.target(), os.path.join(self.dir, "absent.txt"), "cannot read"),
        ):
            for image, rep in ((TEST, report(TEST, test_build=True)), (RELEASE, report(RELEASE))):
                with self.subTest(case=name, test_build=image is TEST):
                    self.assertRefused(needle, image, rep, role="designated-test", target=target, devices=devices)


    def test_records_that_are_no_regular_file_are_refused_without_waiting(self):
        # A FIFO would block the read for good; the guard runs in its own
        # process here, so a hang fails the test instead of stopping it.
        fifo = os.path.join(self.dir, "fifo")
        os.mkfifo(fifo)
        image, rep = self.path("t.bin", merged(TEST)), self.path("r.json", json.dumps(report(TEST, test_build=True)))
        base = ["--image", image, "--report", rep, "--revision", COMMIT, "--role", "designated-test"]
        for name, argv in (
            ("target", base + ["--target", fifo, "--test-devices", self.designated(MAC)]),
            ("list", base + ["--target", self.target(), "--test-devices", fifo]),
        ):
            with self.subTest(record=name):
                code, result = self.run_script(argv)
                self.assertEqual((code, result["ok"]), (1, False))
                self.assertTrue(any("not a regular file" in r for r in result["refusals"]), result["refusals"])

    def test_a_list_that_is_not_utf8_is_refused(self):
        devices = self.path("test-devices.txt", MAC.encode() + b"\n\xff\xfe\n")
        self.assertRefused("not UTF-8", merged(TEST), report(TEST, test_build=True), role="designated-test",
                           target=self.target(), devices=devices)

    def test_a_target_mac_with_a_trailing_newline_is_refused(self):
        result = self.assertRefused("names no MAC", merged(TEST), report(TEST, test_build=True),
                                    role="designated-test", target=self.target(MAC + "\n"), devices=self.designated(MAC))
        self.assertNotIn("mac", result)


class CommandLine(GuardCase):
    def usage(self, argv):
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaises(SystemExit) as raised:
                write_guard.main(argv)
        return raised.exception.code, err.getvalue()

    def test_usage_errors_exit_2(self):
        image, rep = self.path("i.bin", RELEASE), self.path("r.json", json.dumps(report(RELEASE)))
        base = ["--image", image, "--report", rep]
        for name, argv in (
            ("a role it doesn't know", base + ["--revision", COMMIT, "--role", "lab"]),
            ("no role", base + ["--revision", COMMIT]),
            ("no revision", base + ["--role", "player"]),
            ("a short revision", base + ["--revision", "1a2b3c", "--role", "player"]),
            ("an upper-case revision", base + ["--revision", "1A2B3C4", "--role", "player"]),
            ("a revision and a newline", base + ["--revision", COMMIT + "\n", "--role", "player"]),
            ("a revision that is no hex", base + ["--revision", "HEAD", "--role", "player"]),
            ("target without list", base + ["--revision", COMMIT, "--role", "player", "--target", self.target()]),
            ("list without target", base + ["--revision", COMMIT, "--role", "player", "--test-devices", self.designated(MAC)]),
        ):
            with self.subTest(case=name):
                self.assertEqual(self.usage(argv)[0], 2)

    def test_the_script_runs_isolated_with_json_on_stdout(self):
        script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "write_guard.py")
        image, rep = self.path("i.bin", RELEASE), self.path("r.json", json.dumps(report(RELEASE)))
        records = ["--target", self.target(MAC), "--test-devices", self.designated(MAC)]
        for role, extra in (("player", []), ("designated-test", records)):
            done = subprocess.run([sys.executable, "-I", "-B", script, "--image", image, "--report", rep,
                                   "--revision", COMMIT, "--role", role, *extra], capture_output=True, text=True,
                                  cwd=self.dir)
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertEqual(json.loads(done.stdout)["version"], 1)
            self.assertIn("write_guard: OK", done.stderr)
        test_image = self.path("t.bin", TEST)
        done = subprocess.run([sys.executable, "-I", "-B", script, "--image", test_image, "--report", rep,
                               "--revision", COMMIT, "--role", "player"], capture_output=True, text=True, cwd=self.dir)
        self.assertEqual(done.returncode, 1)
        self.assertFalse(json.loads(done.stdout)["ok"])
        help_run = subprocess.run([sys.executable, "-I", "-B", script, "--help"], capture_output=True, text=True)
        self.assertEqual(help_run.returncode, 0)
        self.assertIn("--role", help_run.stdout)


if __name__ == "__main__":
    unittest.main()

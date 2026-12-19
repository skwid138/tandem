#!/usr/bin/env python3
"""Tests for status_summary.py.

The sample line is the one the firmware's host test checks byte for byte
(host-tests/test_status_report.cpp, "a status line has every field"), so the
parser and the firmware agree on the format.

Run: python3 -I firmware/cardputer/scripts/test_status_summary.py
"""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import status_summary  # noqa: E402

FIRMWARE_SAMPLE = (
    "[tandem] status v=1 ev=play up_ms=61000 heap_total=380000 heap_free=230000 heap_largest=110000 "
    "heap_min=200000 stack_size=16384 stack_free_min=3300 frames=12 push_avg_us=13100 push_max_us=13900 "
    "render_avg_us=2100 render_max_us=9000 key_max_us=800 key_us=0 dropped=2 flash_refused=0 "
    "formats_refused=0 fw=0.1.0+gabc1234 boot=0000abcd reset=poweron disp_w=240 disp_h=135")


def line(ev, prefix="12:00:00.000 > ", boot=None, reset=None, **over):
    fields = dict(v=1, ev=ev, up_ms=1000, heap_total=380000, heap_free=230000, heap_largest=110000,
                  heap_min=200000, stack_size=16384, stack_free_min=9000, frames=0, push_avg_us=0, push_max_us=0,
                  render_avg_us=0, render_max_us=0, key_max_us=0, key_us=0, dropped=0, flash_refused=0,
                  formats_refused=0, fw="0.1.0+gabc1234")
    fields.update(over)
    if boot is not None:  # the keys the firmware appends since review 3
        fields["boot"] = boot
        fields["reset"] = reset
    return prefix + "[tandem] status " + " ".join(f"{k}={v}" for k, v in fields.items())


class ParseTest(unittest.TestCase):
    def test_the_firmware_sample_parses(self):
        r = status_summary.parse_line(FIRMWARE_SAMPLE)
        self.assertEqual(r["ev"], "play")
        self.assertEqual(r["heap_largest"], 110000)
        self.assertEqual(r["formats_refused"], 0)
        self.assertEqual(r["fw"], "0.1.0+gabc1234")
        self.assertEqual((r["disp_w"], r["disp_h"]), (240, 135))

    def test_monitor_time_prefix_is_ignored(self):
        self.assertIsNotNone(status_summary.parse_line("17:01:02.345 > " + FIRMWARE_SAMPLE))

    def test_other_lines_and_broken_lines_are_skipped(self):
        self.assertIsNone(status_summary.parse_line("[tandem] tandem-adventure 0.1.0+gabc1234"))
        self.assertIsNone(status_summary.parse_line(FIRMWARE_SAMPLE.replace("v=1", "v=2")))
        self.assertIsNone(status_summary.parse_line(FIRMWARE_SAMPLE.replace("heap_free=230000", "heap_free=x")))
        self.assertIsNone(status_summary.parse_line(FIRMWARE_SAMPLE[:120]))  # cut off mid-line
        self.assertIsNone(status_summary.parse_line(FIRMWARE_SAMPLE.replace("disp_w=240", "disp_w=24x")))
        self.assertIsNone(status_summary.parse_line(FIRMWARE_SAMPLE.replace(" disp_h=135", "")))  # one without the other


class SummaryTest(unittest.TestCase):
    def test_a_clean_session(self):
        lines = [
            "[tandem] tandem-adventure 0.1.0+gabc1234",
            line("boot", up_ms=900, heap_free=240000),
            line("start", up_ms=5000, heap_free=225000),
            line("slow", up_ms=8000, key_us=85000, key_max_us=85000, heap_free=190000, heap_min=150000),
            line("play", up_ms=15000, frames=10, push_avg_us=13000, push_max_us=13500, render_avg_us=1000,
                 render_max_us=3000, heap_free=200000, heap_largest=100000, stack_free_min=6000),
            line("play", up_ms=25000, frames=30, push_avg_us=13400, push_max_us=14100, render_avg_us=2000,
                 render_max_us=5000, heap_free=199000, heap_largest=90000, stack_free_min=5800),
            # an ask replays boot and start unchanged
            line("boot", up_ms=900, heap_free=240000),
            line("start", up_ms=5000, heap_free=225000),
            line("ask", up_ms=26000),
        ]
        s = status_summary.summarise(lines)
        self.assertEqual(s["problems"], [])
        self.assertEqual(s["boots"], 1)
        self.assertEqual(s["starts"], 1)
        self.assertEqual(s["boot"]["heap_free"], 240000)
        self.assertEqual(s["start"]["heap_free"], 225000)
        self.assertEqual(s["play"]["frames"], 40)
        self.assertEqual(s["play"]["push_avg_us"], 13300)  # weighted by frames
        self.assertEqual(s["play"]["push_max_us"], 14100)
        self.assertEqual(s["play"]["render_avg_us"], 1750)
        self.assertEqual(s["play"]["heap_largest_lowest"], 90000)
        self.assertEqual(s["slow"]["key_us_max"], 85000)
        self.assertEqual(s["heap_min_lowest"], 150000)
        self.assertEqual(s["stack_free_min_lowest"], 5800)

    def test_problems(self):
        cases = [
            ([line("boot"), line("boot", up_ms=700)], "restarted 1 time"),
            ([line("boot", flash_refused=1)], "flash_refused"),
            ([line("boot", formats_refused=1)], "formats_refused"),
            ([line("boot", stack_free_min=1023)], "stack_free_min 1023"),
            ([line("boot"), line("play", fw="0.1.0+gdef5678")], "more than one firmware"),
            ([line("boot", fw="0.1.0+gabc1234.dirty")], ".dirty"),
            (["no status here"], "no status lines"),
        ]
        for lines, text in cases:
            with self.subTest(text=text):
                problems = status_summary.summarise(lines)["problems"]
                self.assertTrue(any(text in p for p in problems), problems)

    def test_a_reboot_with_an_identical_boot_line_is_not_hidden(self):
        # The security review's log: the boot line is sampled at a fixed point
        # with the play counters at zero, so after a crash it can repeat
        # exactly. Only an ask may replay it.
        lines = [
            line("boot"),
            line("play", up_ms=11000, frames=5),
            "[tandem] last reset: a crash; waiting for a key",
            line("boot"),
            line("play", up_ms=11000, frames=5),
        ]
        s = status_summary.summarise(lines)
        self.assertEqual(s["boots"], 2)
        self.assertEqual(s["resets"], ["a crash"])
        self.assertTrue(any("restarted 1 time" in p for p in s["problems"]), s["problems"])
        self.assertTrue(any("a crash" in p for p in s["problems"]), s["problems"])

    def test_an_identical_boot_line_without_an_ask_is_a_reboot(self):
        s = status_summary.summarise([line("boot"), line("start"), line("boot"), line("start")])
        self.assertEqual(s["boots"], 2)
        self.assertEqual(s["starts"], 2)
        self.assertTrue(any("restarted" in p for p in s["problems"]))

    def test_replays_count_once_with_or_without_a_start(self):
        with_start = [line("boot"), line("start", up_ms=5000), line("play", up_ms=15000),
                      line("boot"), line("start", up_ms=5000), line("ask", up_ms=16000)]
        without = [line("boot"), line("boot"), line("ask", up_ms=2000)]
        for lines in (with_start, without):
            s = status_summary.summarise(lines)
            self.assertEqual(s["boots"], 1)
            self.assertEqual(s["problems"], [])
        self.assertEqual(status_summary.summarise(with_start)["starts"], 1)

    def test_a_replay_needs_a_matching_earlier_line(self):
        # A boot line followed by an ask but unlike any earlier one is a boot.
        s = status_summary.summarise([line("boot"), line("boot", up_ms=700), line("ask", up_ms=900)])
        self.assertEqual(s["boots"], 2)

    def test_a_replayed_boot_needs_its_start_replayed_too(self):
        # A real reboot with an identical boot line, then a new start, then an
        # ask whose replays were lost: the start is new, so the boot is real.
        s = status_summary.summarise([line("boot"), line("start", up_ms=5000), line("boot"),
                                      line("start", up_ms=6000), line("ask", up_ms=7000)])
        self.assertEqual(s["boots"], 2)
        self.assertEqual(s["starts"], 2)

    def test_a_reset_line_alone_is_a_problem(self):
        s = status_summary.summarise([line("boot"), "[tandem] last reset: a watchdog; waiting for a key"])
        self.assertEqual(s["resets"], ["a watchdog"])
        self.assertTrue(any("a watchdog" in p for p in s["problems"]), s["problems"])

    def test_status_lines_that_dont_parse_are_counted(self):
        broken = FIRMWARE_SAMPLE.replace("frames=12", "frames 12")
        s = status_summary.summarise([line("boot"), broken, FIRMWARE_SAMPLE[:150]])
        self.assertEqual(s["unparsed"], 2)
        self.assertTrue(any("2 status line(s)" in p for p in s["problems"]), s["problems"])

    def test_planned_power_ups_are_not_problems(self):
        # Review 3 (E1), the reviewer's probe A in the current format: stages
        # 5, 6 and 8 each power the device up, and each boot line is replayed
        # by an ask. Three boots, no problem.
        lines = [
            line("boot", up_ms=812, boot="0a0a0a01", reset="poweron"), line("ask", up_ms=20000, boot="0a0a0a01", reset="poweron"),
            line("boot", up_ms=815, boot="0b0b0b02", reset="poweron"), line("start", up_ms=1400, boot="0b0b0b02", reset="poweron"),
            line("play", up_ms=11400, frames=30, boot="0b0b0b02", reset="poweron"),
            line("boot", up_ms=815, boot="0b0b0b02", reset="poweron"), line("start", up_ms=1400, boot="0b0b0b02", reset="poweron"),
            line("ask", up_ms=12000, boot="0b0b0b02", reset="poweron"),
            line("boot", up_ms=811, boot="0c0c0c03", reset="usb"), line("start", up_ms=1390, boot="0c0c0c03", reset="usb"),
            line("play", up_ms=11390, frames=20, boot="0c0c0c03", reset="usb"),
        ]
        s = status_summary.summarise(lines)
        self.assertEqual(s["boots"], 3)
        self.assertEqual(s["problems"], [])
        self.assertEqual([b["reset"] for b in s["boot_resets"]], ["poweron", "poweron", "usb"])

    def test_a_crash_reset_is_a_problem_even_with_an_identical_line(self):
        # Probe B: a power-up, then a panic restart whose line matches except
        # for its reset reason, even if the RNG drew the same boot id.
        lines = [line("boot", up_ms=812, boot="0a0a0a01", reset="poweron"), line("start", up_ms=1400, boot="0a0a0a01", reset="poweron"),
                 "12:00:12.000 > Guru Meditation Error: Core  1 panic'ed (LoadProhibited).",
                 line("boot", up_ms=812, boot="0a0a0a01", reset="panic"),
                 "12:00:13.000 > [tandem] last reset: a crash; waiting for a key"]
        s = status_summary.summarise(lines)
        self.assertEqual(s["boots"], 2)
        self.assertTrue(any("panic" in p for p in s["problems"]), s["problems"])

    def test_every_crash_type_reset_is_a_problem(self):
        for reset in ("panic", "int_wdt", "task_wdt", "wdt", "brownout", "cpu_lockup", "pwr_glitch", "efuse", "unknown"):
            with self.subTest(reset=reset):
                s = status_summary.summarise([line("boot", boot="01234567", reset=reset)])
                self.assertTrue(any(reset in p for p in s["problems"]), s["problems"])
        for reset in ("poweron", "usb", "sw", "ext", "deepsleep", "jtag", "sdio"):
            with self.subTest(reset=reset):
                self.assertEqual(status_summary.summarise([line("boot", boot="01234567", reset=reset)])["problems"], [])

    def test_a_crash_is_not_hidden_by_its_replay(self):
        # The replayed boot line carries the same reason: one problem, not zero.
        lines = [line("boot", boot="0a0a0a01", reset="task_wdt"), line("boot", boot="0a0a0a01", reset="task_wdt"),
                 line("ask", up_ms=3000, boot="0a0a0a01", reset="task_wdt")]
        s = status_summary.summarise(lines)
        self.assertEqual(s["boots"], 1)
        self.assertEqual(len([p for p in s["problems"] if "task_wdt" in p]), 1)

    def test_a_crash_shows_even_if_its_boot_line_was_dropped(self):
        # A boot line can be dropped (no room in the serial buffer); every
        # line carries the reset reason, so the next one still shows it.
        s = status_summary.summarise([line("boot", boot="0a0a0a01", reset="poweron"),
                                      line("play", up_ms=9000, boot="0b0b0b02", reset="brownout")])
        self.assertTrue(any("brownout" in p for p in s["problems"]), s["problems"])

    def test_extra_boots_without_a_reason_still_count_as_restarts(self):
        # Older firmware printed no reset reason: a second boot can't be judged.
        s = status_summary.summarise([line("boot"), line("boot", up_ms=700)])
        self.assertTrue(any("restarted" in p for p in s["problems"]), s["problems"])

    def test_stack_floor_is_not_a_problem(self):
        self.assertEqual(status_summary.summarise([line("boot", stack_free_min=1024)])["problems"], [])

    def test_the_display_size_is_listed(self):
        s = status_summary.summarise([line("boot", disp_w=240, disp_h=135), line("play", disp_w=240, disp_h=135)])
        self.assertEqual(s["problems"], [])
        self.assertEqual(s["display"], ["240x135"])

    def test_a_display_that_is_not_240_by_135_is_a_problem(self):
        # The engine draws 240 x 135; a portrait panel shows it turned and clipped.
        for w, h in ((135, 240), (0, 0), (240, 240)):
            with self.subTest(size=f"{w}x{h}"):
                s = status_summary.summarise([line("boot", disp_w=w, disp_h=h)])
                self.assertEqual(s["display"], [f"{w}x{h}"])
                self.assertTrue(any(f"display is {w}x{h}" in p for p in s["problems"]), s["problems"])

    def test_lines_without_a_display_size_are_not_a_problem(self):
        # Firmware before the display keys: nothing to check.
        s = status_summary.summarise([line("boot"), line("play", frames=3)])
        self.assertEqual(s["problems"], [])
        self.assertEqual(s["display"], [])

    def test_logs_without_status_lines_have_an_empty_display_list(self):
        s = status_summary.summarise(["no status here"])
        self.assertEqual(s["display"], [])

    def test_partial_logs_still_summarise_without_a_problem(self):
        # Review 4, R8: the default mode stays a summary; completeness is --session's job.
        s = status_summary.summarise([line("boot", boot="0a0a0a01", reset="poweron")])
        self.assertEqual(s["problems"], [])
        self.assertEqual(s["evidence"]["boots_with_reset"], 1)
        self.assertEqual(s["evidence"]["play_lines_most_in_one_boot"], 0)

    def test_command_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "device-monitor.log"
            log.write_text("\n".join([line("boot"), line("play", frames=3, push_avg_us=13000)]) + "\n")
            ok = subprocess.run([sys.executable, "-I", str(HERE / "status_summary.py"), str(log)],
                                capture_output=True, text=True)
            self.assertEqual(ok.returncode, 0, ok.stderr)
            self.assertEqual(json.loads(ok.stdout)["play"]["push_avg_us"], 13000)
            log.write_text(line("boot", flash_refused=2) + "\n")
            bad = subprocess.run([sys.executable, "-I", str(HERE / "status_summary.py"), str(log)],
                                 capture_output=True, text=True)
            self.assertEqual(bad.returncode, 1)
            missing = subprocess.run([sys.executable, "-I", str(HERE / "status_summary.py"), str(log) + ".nope"],
                                     capture_output=True, text=True)
            self.assertEqual(missing.returncode, 2)


A, B, C, D = "0a0a0a01", "0b0b0b02", "0c0c0c03", "0d0d0d04"


def session_1_lines():
    """A complete session 1: stages 5, 6, 8 and 9 each power up (A to D); stage 6 loads a role; stage 9 plays
    two minutes. Enter after a power-up replays its boot line; stage 8's boot line was lost (C)."""
    lines = [line("boot", up_ms=812, boot=A, reset="poweron"), line("ask", up_ms=20000, boot=A, reset="poweron"),
             line("boot", up_ms=815, boot=B, reset="poweron"), line("start", up_ms=1400, boot=B, reset="poweron"),
             line("slow", up_ms=3000, key_us=85000, boot=B, reset="poweron"),
             line("play", up_ms=13000, frames=30, boot=B, reset="poweron"),
             line("start", up_ms=1390, boot=C, reset="usb"), line("play", up_ms=11390, frames=10, boot=C, reset="usb"),
             line("boot", up_ms=811, boot=D, reset="poweron"), line("start", up_ms=1380, boot=D, reset="poweron"),
             line("slow", up_ms=2900, key_us=84000, boot=D, reset="poweron")]
    lines += [line("play", up_ms=11380 + 10000 * i, frames=20, push_avg_us=13100, boot=D, reset="poweron")
              for i in range(12)]
    return lines


BOOTS = [{"boot": A, "reset": "poweron"}, {"boot": B, "reset": "poweron"}, {"boot": C, "reset": "usb"},
         {"boot": D, "reset": "poweron"}]


class SessionTest(unittest.TestCase):
    """Review 4, R8: --session 1 says whether the logs hold session 1's evidence, not only whether they show a fault."""

    def verdict(self, lines):
        return status_summary.session_verdict(status_summary.summarise(lines), 1)

    def test_a_complete_session(self):
        self.assertEqual(self.verdict(session_1_lines()),
                         {"id": 1, "verdict": "complete", "missing": [], "problems": [], "boots": BOOTS})

    def test_each_missing_piece_of_evidence(self):
        full = session_1_lines()
        cases = [
            ("boots", [r for r in full if f"boot={A}" not in r], "3 boot(s) with a reset reason; session 1 has 4"),
            ("boot line", [r for r in full if "ev=boot" not in r], "no boot line"),
            ("start", [r for r in full if "ev=start" not in r], "no start line"),
            ("slow", [r for r in full if "ev=slow" not in r], "no slow line"),
            ("play", full[:-1], "11 play lines"),
            # Review 5, F2: frames from another boot don't time stage 9's play.
            ("frames", [r.replace("frames=20", "frames=0") for r in full], "no frames"),
            ("dropped", full + [line("play", up_ms=999999, dropped=3, frames=1, boot=D, reset="poweron")],
             "dropped=3"),
        ]
        for name, lines, text in cases:
            with self.subTest(name=name):
                v = self.verdict(lines)
                self.assertEqual(v["verdict"], "incomplete")
                self.assertEqual(v["problems"], [])
                self.assertTrue(any(text in m for m in v["missing"]), v["missing"])

    def test_play_lines_count_per_boot(self):
        # Twelve play lines spread over two boots are not two minutes of play.
        full = session_1_lines()
        split = full[:11] + [r.replace(f"boot={D}", "boot=0e0e0e05") if i % 2 else r
                             for i, r in enumerate(full[11:])]
        v = self.verdict(split)
        self.assertEqual(v["verdict"], "incomplete")
        self.assertTrue(any("6 play lines" in m for m in v["missing"]), v["missing"])

    def test_frames_must_come_from_a_boot_with_twelve_play_lines(self):
        full = session_1_lines()
        idle = [r.replace("frames=20", "frames=0") if f"boot={D}" in r and "ev=play" in r else r for r in full]
        v = self.verdict(idle)
        self.assertEqual(v["verdict"], "incomplete")
        self.assertTrue(any("no frames" in m for m in v["missing"]), v["missing"])
        one = [r for r in idle]
        one[-1] = one[-1].replace("frames=0", "frames=1")
        self.assertEqual(self.verdict(one)["verdict"], "complete")

    def test_replayed_boot_ids_count_once(self):
        lines = session_1_lines() + [line("boot", up_ms=812, boot=A, reset="poweron")] * 3
        s = status_summary.summarise(lines)
        self.assertEqual(s["evidence"]["boots_with_reset"], 4)
        self.assertEqual(s["repeated_lines"], 3)

    def test_logs_read_twice_count_once(self):
        # Review 5, F2: the same log passed twice (or a glob that matches it twice) adds no evidence.
        full = session_1_lines()
        once, twice = status_summary.summarise(full), status_summary.summarise(full + full)
        self.assertEqual(twice["evidence"], once["evidence"])
        self.assertEqual(twice["repeated_lines"], len(full))
        self.assertEqual(twice["play"], once["play"])
        half = [r for r in full if not ("ev=play" in r and f"boot={D}" in r)][:11] + full[11:17]
        v = self.verdict(half + half)
        self.assertEqual(v["verdict"], "incomplete")
        self.assertTrue(any("6 play lines" in m for m in v["missing"]), v["missing"])

    def test_lines_without_a_reset_reason_are_not_boot_evidence(self):
        lines = [r.replace(" reset=poweron", "").replace(" reset=usb", "") for r in session_1_lines()]
        v = self.verdict(lines)
        self.assertTrue(any("0 boot(s) with a reset reason" in m for m in v["missing"]), v["missing"])

    def test_every_boot_is_listed_from_any_line(self):
        # Review 5, F1: stage 8's boot (C) has no boot line; the list still shows it and its reason.
        s = status_summary.summarise(session_1_lines())
        self.assertNotIn(C, [b["boot"] for b in s["boot_resets"]])
        self.assertEqual(status_summary.session_verdict(s, 1)["boots"], BOOTS)

    def test_an_unplanned_reset_is_a_problem_in_session_1(self):
        # Review 5, F1: the game build has no software restart, and stage 10 comes after this summary, so
        # only poweron and usb are planned. The reset may show only in play lines.
        for reset in ("sw", "ext", "deepsleep", "jtag", "sdio"):
            with self.subTest(reset=reset):
                lines = session_1_lines() + [line("play", up_ms=11000, frames=5, boot="0f0f0f06", reset=reset)]
                v = self.verdict(lines)
                self.assertEqual(v["verdict"], "problems")
                self.assertTrue(any("0f0f0f06" in p and reset in p for p in v["problems"]), v["problems"])
                self.assertIn({"boot": "0f0f0f06", "reset": reset}, v["boots"])
                # Not a problem outside session 1: stage 10's own `reset` gives sw.
                self.assertEqual(status_summary.summarise(lines)["problems"], [])

    def test_a_crash_reset_is_listed_once(self):
        v = self.verdict(session_1_lines() + [line("play", boot="0e0e0e05", reset="panic")])
        self.assertEqual(v["verdict"], "problems")
        self.assertEqual(len([p for p in v["problems"] if "0e0e0e05" in p]), 1, v["problems"])

    def test_problems_outrank_missing_evidence(self):
        v = self.verdict(session_1_lines()[:3] + [line("play", flash_refused=1, boot=B, reset="poweron")])
        self.assertEqual(v["verdict"], "problems")
        self.assertTrue(v["missing"])
        self.assertTrue(any("flash_refused" in p for p in v["problems"]), v["problems"])

    def test_a_session_with_the_right_display_is_complete(self):
        lines = [l.replace(" boot=", " disp_w=240 disp_h=135 boot=") for l in session_1_lines()]
        s = status_summary.summarise(lines)
        self.assertEqual(s["display"], ["240x135"])
        self.assertEqual(status_summary.session_verdict(s, 1)["verdict"], "complete")

    def test_a_wrong_display_is_a_session_1_problem(self):
        lines = [l.replace(" boot=", " disp_w=135 disp_h=240 boot=") for l in session_1_lines()]
        v = status_summary.session_verdict(status_summary.summarise(lines), 1)
        self.assertEqual(v["verdict"], "problems")
        self.assertTrue(any("display is 135x240" in p for p in v["problems"]), v["problems"])

    def test_no_lines_at_all_is_incomplete_not_a_fault(self):
        v = self.verdict(["nothing from the device"])
        self.assertEqual(v["verdict"], "incomplete")
        self.assertEqual(v["problems"], [])
        self.assertTrue(any("no status lines" in m for m in v["missing"]), v["missing"])
        # A reset line without any status line is still a fault.
        self.assertEqual(self.verdict(["[tandem] last reset: a crash; waiting for a key"])["verdict"], "problems")

    def run_cli(self, lines, *args):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "device-monitor.log"
            log.write_text("\n".join(lines) + "\n")
            proc = subprocess.run([sys.executable, "-I", str(HERE / "status_summary.py"), *args, str(log)],
                                  capture_output=True, text=True)
        return proc.returncode, (json.loads(proc.stdout) if proc.stdout.strip() else None), proc.stderr

    def test_session_exit_codes(self):
        code, result, err = self.run_cli(session_1_lines(), "--session", "1")
        self.assertEqual(code, 0, err)
        self.assertEqual(result["version"], 1)
        self.assertEqual(result["session"]["verdict"], "complete")
        code, result, err = self.run_cli(session_1_lines()[:5], "--session", "1")
        self.assertEqual(code, 1)
        self.assertEqual(result["session"]["verdict"], "incomplete")
        self.assertIn("session 1: incomplete", err)
        code, result, _ = self.run_cli(session_1_lines() + [line("boot", flash_refused=1)], "--session", "1")
        self.assertEqual(code, 1)
        self.assertEqual(result["session"]["verdict"], "problems")
        code, result, _ = self.run_cli(session_1_lines(), "--session", "2")
        self.assertEqual(code, 2)
        self.assertIsNone(result)

    def test_the_default_mode_is_unchanged_for_partial_logs(self):
        code, result, err = self.run_cli(session_1_lines()[:5])
        self.assertEqual(code, 0, err)
        self.assertNotIn("session", result)
        self.assertEqual(result["evidence"]["starts"], 1)


if __name__ == "__main__":
    unittest.main(verbosity=1)

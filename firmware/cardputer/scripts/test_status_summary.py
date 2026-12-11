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
    "formats_refused=0 fw=0.1.0+gabc1234")


def line(ev, prefix="12:00:00.000 > ", **over):
    fields = dict(v=1, ev=ev, up_ms=1000, heap_total=380000, heap_free=230000, heap_largest=110000,
                  heap_min=200000, stack_size=16384, stack_free_min=9000, frames=0, push_avg_us=0, push_max_us=0,
                  render_avg_us=0, render_max_us=0, key_max_us=0, key_us=0, dropped=0, flash_refused=0,
                  formats_refused=0, fw="0.1.0+gabc1234")
    fields.update(over)
    return prefix + "[tandem] status " + " ".join(f"{k}={v}" for k, v in fields.items())


class ParseTest(unittest.TestCase):
    def test_the_firmware_sample_parses(self):
        r = status_summary.parse_line(FIRMWARE_SAMPLE)
        self.assertEqual(r["ev"], "play")
        self.assertEqual(r["heap_largest"], 110000)
        self.assertEqual(r["formats_refused"], 0)
        self.assertEqual(r["fw"], "0.1.0+gabc1234")

    def test_monitor_time_prefix_is_ignored(self):
        self.assertIsNotNone(status_summary.parse_line("17:01:02.345 > " + FIRMWARE_SAMPLE))

    def test_other_lines_and_broken_lines_are_skipped(self):
        self.assertIsNone(status_summary.parse_line("[tandem] tandem-adventure 0.1.0+gabc1234"))
        self.assertIsNone(status_summary.parse_line(FIRMWARE_SAMPLE.replace("v=1", "v=2")))
        self.assertIsNone(status_summary.parse_line(FIRMWARE_SAMPLE.replace("heap_free=230000", "heap_free=x")))
        self.assertIsNone(status_summary.parse_line(FIRMWARE_SAMPLE[:120]))  # cut off mid-line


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

    def test_stack_floor_is_not_a_problem(self):
        self.assertEqual(status_summary.summarise([line("boot", stack_free_min=1024)])["problems"], [])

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


if __name__ == "__main__":
    unittest.main(verbosity=1)

#!/usr/bin/env python3
"""Summarise the firmware's status lines from serial logs (docs/hardware-session-1.md).

Reads logs written by `pio device monitor` (with or without its time filter),
finds every `[tandem] status v=1 ...` line (format: firmware/cardputer/README.md,
"Status lines") and prints one JSON summary on stdout: the boot and start
figures, the extremes during play, slow keys, reboots, and problems.

Exit codes: 0 summary without problems, 1 problems found (listed in the JSON,
also on stderr), 2 usage error. Stdlib only; run with python3 -I.
"""

import argparse
import json
import sys
from pathlib import Path

MARKER = "[tandem] status "
NUMERIC = ("up_ms", "heap_total", "heap_free", "heap_largest", "heap_min", "stack_size", "stack_free_min",
           "frames", "push_avg_us", "push_max_us", "render_avg_us", "render_max_us", "key_max_us", "key_us",
           "dropped", "flash_refused", "formats_refused")
# Below this, the loop task's stack is too close to overflowing (the static
# bound leaves about 3.3 KB on the worst path; docs/research/embedded-platform.md).
STACK_FLOOR = 1024


def parse_line(line):
    """The fields of one status line as a dict, or None if it isn't one."""
    at = line.find(MARKER)
    if at < 0:
        return None
    fields = {}
    for token in line[at + len(MARKER):].split():
        key, sep, value = token.partition("=")
        if not sep:
            return None
        fields[key] = value
    if fields.get("v") != "1" or "ev" not in fields:
        return None
    try:
        for key in NUMERIC:
            fields[key] = int(fields[key])
    except (KeyError, ValueError):
        return None
    return fields


def summarise(lines):
    records = [r for r in (parse_line(line) for line in lines) if r is not None]
    problems = []
    if not records:
        return {"version": 1, "lines": 0, "problems": ["no status lines found"]}

    # An ask replays boot and start unchanged: count each distinct one once.
    def distinct(event):
        seen = []
        for r in records:
            if r["ev"] == event and r not in seen:
                seen.append(r)
        return seen

    boots = distinct("boot")
    starts = distinct("start")
    play = [r for r in records if r["ev"] == "play"]
    slow = [r for r in records if r["ev"] == "slow"]
    firmware = sorted({r.get("fw", "") for r in records})

    summary = {
        "version": 1,
        "lines": len(records),
        "firmware": firmware,
        "boots": len(boots),
        "starts": len(starts),
        "boot": boots[-1] if boots else None,
        "start": starts[-1] if starts else None,
        "play": None,
        "slow": None,
        "heap_min_lowest": min(r["heap_min"] for r in records),
        "stack_free_min_lowest": min(r["stack_free_min"] for r in records),
        "dropped": max(r["dropped"] for r in records),
        "problems": problems,
    }
    if play:
        frames = sum(r["frames"] for r in play)
        summary["play"] = {
            "lines": len(play),
            "frames": frames,
            "push_avg_us": round(sum(r["push_avg_us"] * r["frames"] for r in play) / frames) if frames else 0,
            "push_max_us": max(r["push_max_us"] for r in play),
            "render_avg_us": round(sum(r["render_avg_us"] * r["frames"] for r in play) / frames) if frames else 0,
            "render_max_us": max(r["render_max_us"] for r in play),
            "key_max_us": max(r["key_max_us"] for r in play),
            "heap_free_lowest": min(r["heap_free"] for r in play),
            "heap_largest_lowest": min(r["heap_largest"] for r in play),
        }
    if slow:
        summary["slow"] = {
            "lines": len(slow),
            "key_us_max": max(r["key_us"] for r in slow),
            "heap_free_lowest": min(r["heap_free"] for r in slow),
        }

    if len(firmware) > 1:
        problems.append(f"more than one firmware version in these logs: {', '.join(firmware)}")
    if any(f.endswith(".dirty") for f in firmware):
        problems.append("built from a changed tree (.dirty): the digest can't be tied to a commit")
    if len(boots) > 1:
        problems.append(f"{len(boots)} boots: the device restarted {len(boots) - 1} time(s); check the log for why")
    if max(r["flash_refused"] for r in records) > 0:
        problems.append("flash_refused > 0: something tried to write the flash")
    if max(r["formats_refused"] for r in records) > 0:
        problems.append("formats_refused > 0: something tried to format the SD card")
    if summary["stack_free_min_lowest"] < STACK_FLOOR:
        problems.append(f"stack_free_min {summary['stack_free_min_lowest']} B is below {STACK_FLOOR} B")
    return summary


def main(argv=None):
    parser = argparse.ArgumentParser(description="Summarise Tandem firmware status lines from serial logs.")
    parser.add_argument("logs", nargs="+", help="log files, in time order")
    args = parser.parse_args(argv)
    lines = []
    for path in args.logs:
        try:
            lines += Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError as e:
            print(f"status_summary: cannot read {path}: {e}", file=sys.stderr)
            return 2
    summary = summarise(lines)
    json.dump(summary, sys.stdout, indent=2)
    sys.stdout.write("\n")
    for problem in summary["problems"]:
        print(f"status_summary: {problem}", file=sys.stderr)
    return 1 if summary["problems"] else 0


if __name__ == "__main__":
    sys.exit(main())

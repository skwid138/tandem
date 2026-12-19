#!/usr/bin/env python3
"""Summarise the firmware's status lines from serial logs (docs/hardware-session-1.md).

Reads logs written by `pio device monitor` (with or without its time filter),
finds every `[tandem] status v=1 ...` line (format: firmware/cardputer/README.md,
"Status lines") and every `[tandem] last reset: ...` line, and prints one JSON
summary on stdout: the boot and start figures, the extremes during play, slow
keys, restarts, and problems.

An `ask` replays the kept boot and start lines unchanged, so a repeated line
is a replay only where an ask put it: it equals an earlier line of its kind
and the ask follows at once (after the replayed start, if any). Since review
3 every line also carries `boot=` (an id drawn at each boot) and `reset=`
(esp_reset_reason), so a real boot's line differs from the last one. A
crash-type reset is a problem wherever its line appears, replayed or not, so
neither a repeated id nor a lost line can hide it. Planned power-ups
(poweron, usb, sw, ...) are not problems. Older lines without `reset=` can't
be judged: more than one boot among them is reported as a possible restart.

A line that carries a boot id and equals an earlier one is the same sample:
an ask's replay, or a log read twice. It counts once (`repeated_lines` says
how many were dropped). Lines without a boot id (older firmware) all count,
because an identical one can be a real reboot.

The summary's `evidence` lists what the logs hold (boots with a reset
reason, boot and start lines, slow lines, play lines and frames per boot,
dropped). By default it is only information: partial logs summarise without
a problem.

--session 1 also judges whether the logs are session 1's complete evidence
(docs/hardware-session-1.md, stages 5 to 9), as `session.verdict`:
  complete    no problem, and every item below is there;
  problems    a fault was found (the problems above, and any boot whose reset
              reason is not a planned power-up); missing items listed too;
  incomplete  no fault found, but `session.missing` lists what isn't there.
`session.boots` lists every boot id with its reset reason, from any line, so
a boot whose boot line was lost still shows. Session 1's planned resets are
poweron and usb only: the game build has no software restart (esp_restart is
in the diagnostics build only, src/main.cpp) and stage 10 comes after this
summary, so sw, ext, deepsleep, jtag or sdio is a problem here, and a crash
reason is one anyway.
Session 1 needs: at least 4 boots with a reset reason (the power-ups of
stages 5, 6, 8 and 9, counted by distinct boot id over all lines); a boot
line (the boot figures stage 5 records); a start line (stage 6); a slow line
(stage 6's role load; the lines can't tell a load from a save; one is printed
only for a key that took 20 ms or more, so a faster load leaves none: the
runbook says how to report that, and the requirement is reviewed after the
first measurements, closeout review N6); 12 play lines
from one boot (stage 9's two minutes at one line per 10 s,
StatusReporter::kPeriodMs) with frames in that boot's lines; and dropped = 0
(otherwise lines are missing from the logs). Logs without any status line
are incomplete, not a fault.

Lines from firmware that reports the display's size (`disp_w`, `disp_h`,
appended after `reset`) are checked against the engine's 240 x 135 frame:
any other size is a problem, because the picture is then turned or clipped
(a portrait panel shows the frame 135 pixels wide). Older lines without the
keys aren't judged, and --session 1 doesn't require them: session 1 also
runs on firmware that predates them, and its stage 5 checks the screen by
eye.

Exit codes: 0 summary without problems (with --session: complete), 1
problems found (listed in the JSON, also on stderr; with --session: problems
or incomplete, told apart by `session.verdict`), 2 usage error. Incomplete
evidence is a soft "no" like a problem, not a usage or upstream error, so it
shares exit 1. Stdlib only; run with python3 -I.
"""

import argparse
import json
import sys
from pathlib import Path

MARKER = "[tandem] status "
RESET_MARKER = "[tandem] last reset: "
NUMERIC = ("up_ms", "heap_total", "heap_free", "heap_largest", "heap_min", "stack_size", "stack_free_min",
           "frames", "push_avg_us", "push_max_us", "render_avg_us", "render_max_us", "key_max_us", "key_us",
           "dropped", "flash_refused", "formats_refused")
# esp_reset_reason values (the firmware's resetName) that mean something went
# wrong. Everything else (poweron, usb, sw, ext, deepsleep, jtag, sdio) is a
# planned start.
BAD_RESETS = {"panic", "int_wdt", "task_wdt", "wdt", "brownout", "cpu_lockup", "pwr_glitch", "efuse", "unknown"}
# Below this, the loop task's stack is too close to overflowing (the static
# bound leaves about 3.3 KB on the worst path; docs/research/embedded-platform.md).
STACK_FLOOR = 1024
NO_LINES = "no status lines found"
# Session 1's evidence (docs/hardware-session-1.md, stages 5 to 9).
SESSION_1_BOOTS = 4  # power-ups in stages 5, 6, 8 and 9
SESSION_1_PLAY_LINES = 12  # stage 9: at least 2 minutes of play, a line per 10 s
SESSION_1_RESETS = {"poweron", "usb"}  # the only planned resets before stage 10
# The engine's frame (tandem::kScreenWidth x kScreenHeight); the panel must
# report the same size once the firmware has set its rotation.
DISPLAY_SIZE = "240x135"
DISPLAY_KEYS = ("disp_w", "disp_h")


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
        # Optional (appended later), but the firmware writes both or neither.
        present = [key for key in DISPLAY_KEYS if key in fields]
        if present and len(present) != len(DISPLAY_KEYS):
            return None
        for key in present:
            fields[key] = int(fields[key])
    except (KeyError, ValueError):
        return None
    return fields


def parse_reset(line):
    """The reason in a `[tandem] last reset: <why>; waiting for a key` line, or None."""
    at = line.find(RESET_MARKER)
    if at < 0:
        return None
    return line[at + len(RESET_MARKER):].split(";", 1)[0].strip()


def is_replay(records, i):
    """Whether records[i] (a boot or start line) is an ask's replay of an earlier one."""
    r = records[i]
    if r not in records[:i]:
        return False
    after = records[i + 1:i + 3]
    if r["ev"] == "boot" and after and after[0]["ev"] == "start":
        return len(after) == 2 and after[1]["ev"] == "ask" and after[0] in records[:i]
    return bool(after) and after[0]["ev"] == "ask"


def unique(records):
    """(records, repeats): a record with a boot id that equals an earlier one is dropped.

    Every field equal, the boot id and up_ms among them, means the same
    sample: an ask's replay or a log read twice. Without a boot id an equal
    line can be a real reboot (the review-3 case), so those all stay.
    """
    seen = set()
    kept = []
    for r in records:
        key = tuple(sorted(r.items())) if r.get("boot") else None
        if key is not None and key in seen:
            continue
        if key is not None:
            seen.add(key)
        kept.append(r)
    return kept, len(records) - len(kept)


def boot_reasons(records):
    """[{"boot", "reset"}] for every boot id with a reset reason, from any line, in order of first appearance."""
    pairs = []
    for r in records:
        pair = {"boot": r.get("boot"), "reset": r.get("reset")}
        if pair["boot"] and pair["reset"] and pair not in pairs:
            pairs.append(pair)
    return pairs


def evidence_of(records, boots, starts, slow, play):
    """What the logs hold of a session's evidence (information; session_verdict judges it)."""
    per_boot = {}
    for r in play:
        entry = per_boot.setdefault(r.get("boot"), {"boot": r.get("boot"), "lines": 0, "frames": 0})
        entry["lines"] += 1
        entry["frames"] += r["frames"]
    reasons = boot_reasons(records)
    return {
        "boots_with_reset": len(reasons),
        "boot_reasons": reasons,
        "boot_lines": len(boots),
        "starts": len(starts),
        "slow_lines": len(slow),
        "play_lines_most_in_one_boot": max((e["lines"] for e in per_boot.values()), default=0),
        "play_by_boot": list(per_boot.values()),
        "dropped": max((r["dropped"] for r in records), default=0),
    }


def session_verdict(summary, session):
    """{"id", "verdict", "missing", "problems", "boots"} for session 1's evidence."""
    ev = summary["evidence"]
    missing = []
    if summary["lines"] == 0:
        missing.append("no status lines in these logs")
    if ev["boots_with_reset"] < SESSION_1_BOOTS:
        missing.append(f"{ev['boots_with_reset']} boot(s) with a reset reason; session 1 has {SESSION_1_BOOTS} "
                       "power-ups (stages 5, 6, 8 and 9)")
    if ev["boot_lines"] < 1:
        missing.append("no boot line: the boot figures (stage 5) aren't in the logs")
    if ev["starts"] < 1:
        missing.append("no start line (stage 6: the game created from the card)")
    if ev["slow_lines"] < 1:
        missing.append("no slow line (stage 6: the role load)")
    full = [e for e in ev["play_by_boot"] if e["lines"] >= SESSION_1_PLAY_LINES]
    if not full:
        missing.append(f"at most {ev['play_lines_most_in_one_boot']} play lines from one boot; stage 9 needs "
                       f"{SESSION_1_PLAY_LINES} (two minutes of play)")
    elif not any(e["frames"] > 0 for e in full):
        missing.append(f"no frames in the play lines of the boot(s) with {SESSION_1_PLAY_LINES} or more "
                       f"({', '.join(str(e['boot']) for e in full)}): no frame timing (stage 9 plays with text "
                       "appearing)")
    if ev["dropped"] > 0:
        missing.append(f"dropped={ev['dropped']}: status lines the firmware couldn't send are not in the logs")
    # No lines at all is missing evidence, not a fault the device showed.
    faults = [p for p in summary["problems"] if p != NO_LINES]
    boots = ev["boot_reasons"]
    # Crash reasons are problems already; the other unplanned ones only here.
    faults += [f"boot {b['boot']} followed a {b['reset']} reset: session 1 plans only poweron and usb (no software "
               "restart in the game build; stage 10 comes later)"
               for b in boots if b["reset"] not in SESSION_1_RESETS and b["reset"] not in BAD_RESETS]
    verdict = "problems" if faults else "incomplete" if missing else "complete"
    return {"id": session, "verdict": verdict, "missing": missing, "problems": faults, "boots": boots}


def summarise(lines):
    records = []
    resets = []
    unparsed = 0
    for line in lines:
        r = parse_line(line)
        if r is not None:
            records.append(r)
        elif MARKER in line:
            unparsed += 1
        reason = parse_reset(line)
        if reason is not None:
            resets.append(reason)
    problems = []
    if unparsed:
        problems.append(f"{unparsed} status line(s) could not be parsed")
    for reason in resets:
        problems.append(f"the device restarted after {reason} (a '[tandem] last reset' line)")
    records, repeated = unique(records)
    if not records:
        problems.insert(0, NO_LINES)
        return {"version": 1, "lines": 0, "repeated_lines": 0, "unparsed": unparsed, "resets": resets,
                "display": [], "problems": problems, "evidence": evidence_of([], [], [], [], [])}

    boots = [r for i, r in enumerate(records) if r["ev"] == "boot" and not is_replay(records, i)]
    starts = [r for i, r in enumerate(records) if r["ev"] == "start" and not is_replay(records, i)]
    play = [r for r in records if r["ev"] == "play"]
    slow = [r for r in records if r["ev"] == "slow"]
    firmware = sorted({r.get("fw", "") for r in records})
    display = sorted({f"{r['disp_w']}x{r['disp_h']}" for r in records if "disp_w" in r})

    summary = {
        "version": 1,
        "lines": len(records),
        "repeated_lines": repeated,
        "unparsed": unparsed,
        "resets": resets,
        "firmware": firmware,
        "display": display,
        "boots": len(boots),
        "boot_resets": [{"boot": r.get("boot"), "reset": r.get("reset")} for r in boots],
        "starts": len(starts),
        "boot": boots[-1] if boots else None,
        "start": starts[-1] if starts else None,
        "play": None,
        "slow": None,
        "heap_min_lowest": min(r["heap_min"] for r in records),
        "stack_free_min_lowest": min(r["stack_free_min"] for r in records),
        "dropped": max(r["dropped"] for r in records),
        "problems": problems,
        "evidence": evidence_of(records, boots, starts, slow, play),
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
    for size in display:
        if size != DISPLAY_SIZE:
            problems.append(f"the display is {size} (disp_w x disp_h), not {DISPLAY_SIZE}: the picture is turned "
                            "or clipped")
    if any(f.endswith(".dirty") for f in firmware):
        problems.append("built from a changed tree (.dirty): the digest can't be tied to a commit")
    bad = []
    for r in records:
        reset = r.get("reset")
        # Any line, not just boot lines: a boot line can be dropped when the
        # serial buffer is full, and every line carries the reason.
        if reset in BAD_RESETS and (r.get("boot"), reset) not in bad:
            bad.append((r.get("boot"), reset))
    for boot_id, reset in bad:
        problems.append(f"boot {boot_id} followed a {reset} reset: something went wrong before it")
    unexplained = [r for r in boots[1:] if "reset" not in r]
    if unexplained:
        problems.append(f"{len(boots)} boots: the device restarted {len(unexplained)} time(s) without a reset "
                        "reason in its lines (older firmware); check the log for why")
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
    parser.add_argument("--session", type=int, choices=[1],
                        help="also judge whether the logs are that session's complete evidence "
                             "(docs/hardware-session-1.md, stage 9)")
    args = parser.parse_args(argv)
    lines = []
    for path in args.logs:
        try:
            lines += Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError as e:
            print(f"status_summary: cannot read {path}: {e}", file=sys.stderr)
            return 2
    summary = summarise(lines)
    if args.session:
        summary["session"] = session_verdict(summary, args.session)
    json.dump(summary, sys.stdout, indent=2)
    sys.stdout.write("\n")
    for problem in summary["problems"]:
        print(f"status_summary: {problem}", file=sys.stderr)
    if not args.session:
        return 1 if summary["problems"] else 0
    verdict = summary["session"]
    for item in verdict["missing"]:
        print(f"status_summary: missing: {item}", file=sys.stderr)
    print(f"status_summary: session {verdict['id']}: {verdict['verdict']}", file=sys.stderr)
    return 0 if verdict["verdict"] == "complete" else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Targeted mutation check for the native-firmware experiment (README.md).

Copies firmware/cardputer/src (or --fw-src) to a scratch directory, applies
one mutant at a time (exact text replacements, each of which must match once),
rebuilds the native binary from the copy and runs run-experiment.sh. A mutant
is killed when any scenario's result differs from the unmutated copy's (a pass
fails, or a failing finding starts passing), survives when none does. A mutant
whose only differences are `error` rows (a reference or harness step failed,
not the firmware's behaviour) is inconclusive: reported, never counted as a
kill. So is a run that didn't finish: no summary.json,
a timeout, or a run-experiment.sh exit other than 0 or 1 (2 usage, 3 a binary is
missing); its exit is recorded as runExit. The real sources are never modified.

The keyboard reader has two versions: before the overflow fix (the batch loop
and the reset in Keyboard::poll) and after it (applyKeyBatch in keyboard.hpp,
and a full FIFO counted as an overflow). The mutants that touch it have one
form for each; the check detects the version and stops if the tree matches
neither.

Usage:
  python3 -I mutation-check.py --headless <tandem-headless> --work <new dir> [--only M1,X2] [--fw-src DIR]
                                [--jobs N]

Prints one JSON object on stdout ("version": 1). Exit: 0 when every mutant
had its expected outcome, 1 otherwise, 2 usage or a tree the mutants don't fit
(every selected mutant's text is checked before anything is built; the misfits
are listed on stderr, nothing on stdout). tests/test_mutation_check.py checks
every mutant against the tree's own sources, so a firmware change to a mutated
line shows in the registered tests.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FW_SRC = os.path.normpath(os.path.join(HERE, "..", "cardputer", "src"))
LIBDEPS = os.path.normpath(os.path.join(HERE, "..", "cardputer", ".pio", "libdeps", "cardputer"))

# A run that takes longer than this is stuck; the harness's own wall-clock
# limit should end it first.
RUN_TIMEOUT_S = 600

KEYBOARD_OVERFLOW_BEFORE = (
    "  if (d.overflow) {\n"
    "    // Events were lost, maybe releases: forget every held key and modifier\n"
    "    // rather than keep one \"down\" forever. Keys still held count again from\n"
    "    // their next press.\n"
    "    ++overflows_;\n"
    "    keys_.reset();\n"
    "    Serial.println(\"[tandem] keyboard FIFO overflowed; all keys released\");\n"
    "  }\n"
)
REPEAT_LINE = "  if (const auto event = keys_.repeat(nowMs)) handler(*event);\n"
KEYBOARD_OVERFLOW_AFTER = (
    "  if (d.overflow) {\n"
    "    ++overflows_;\n"
    "    keys_.reset();\n"
    "    Serial.println(\"[tandem] keyboard FIFO overflowed; all keys released\");\n"
    "  }\n"
) + REPEAT_LINE
# The same code after the overflow change (#36).
OLD_OVERFLOW_FLAG = "  d.overflow = (status & reg::kIntOverflow) != 0;"
FIXED_OVERFLOW_FLAG = "  d.overflow = (status & reg::kIntOverflow) != 0 || pending >= reg::kFifoDepth;"
FIXED_BATCH_RESET = "  if (d.overflow) {\n    keys.reset();\n  }\n  return d.overflow;\n"
FIXED_BATCH_LOOP = "  for (int i = 0; i < d.count; ++i) {\n    const KeyTransition& t = d.events[i];\n"

# Text that identifies each version; each must occur exactly once, and none of
# the other version's.
KEYBOARD_VERSIONS = {
    "before-fix": [("keyboard.cpp", KEYBOARD_OVERFLOW_BEFORE), ("tca8418.cpp", OLD_OVERFLOW_FLAG)],
    "fixed": [("keyboard.hpp", FIXED_BATCH_RESET), ("keyboard.hpp", FIXED_BATCH_LOOP),
              ("tca8418.cpp", FIXED_OVERFLOW_FLAG)],
}
NSS_DESELECT = "  // Deselect the radio before anything clocks the shared SPI lines."
SPI_BEGIN = "  SPI.begin(kSdSck, kSdMiso, kSdMosi, -1);\n"
GPIO_LATCH = "  gpio_set_level(static_cast<gpio_num_t>(kLoraNss), 1);\n"

# Expected outcomes:
#   kill        a scenario must fail
#   pinned      killed only because the harness takes rotation 0 as upright
#               (--expect-rotation); not evidence about the device
#   equivalent  cannot change behaviour; must survive
#   unreachable the native suite can't reach it end to end (see why); must
#               survive here, covered elsewhere
#   blind       outside the model (electrical); must survive
#   fix         a candidate fix: exactly the listed failing scenarios become
#               passes (FIXES), the matrix reaches 12/12 where listed, and
#               nothing else changes
# A mutant whose edits are a dict has one form per keyboard version; a version
# missing from the dict skips it (the candidate fixes are already in a fixed
# tree, where REV-* undo them instead).
MUTANTS = [
    ("M1", [("main.cpp", GPIO_LATCH, "")],
     "radio NSS latch not set before G5 becomes an output (a low pulse on G5)", "kill"),
    ("M2", [("main.cpp", SPI_BEGIN, ""), ("main.cpp", NSS_DESELECT, SPI_BEGIN + NSS_DESELECT)],
     "SPI.begin moved before the radio is deselected", "kill"),
    ("M3", [("main.cpp", "  M5.Display.setRotation(0);", "  M5.Display.setRotation(1);")],
     "portrait rotation (the pre-#28 bug)", "kill"),
    ("M4", [("main.cpp", "  M5.Display.setRotation(0);", "  M5.Display.setRotation(2);")],
     "the other landscape rotation (180 degrees)", "pinned"),
    ("M5", [("main.cpp", "    SD.end();\n    mounted_ = false;", "    mounted_ = false;")],
     "remount without SD.end(): a stale mount after a card swap", "kill"),
    ("M6", [("main.cpp", "kSdMaxOpenFiles, false);", "kSdMaxOpenFiles, true);")],
     "SD.begin(format_if_empty = true)", "kill"),
    ("M7", [("main.cpp", "    if (event.key == tandem::Key::Enter) {\n      startGame();  // Enter tries again",
             "    if (event.key != tandem::Key::Enter) {\n      startGame();  // Enter tries again")],
     "the No-SD-card screen retries on the wrong keys", "kill"),
    ("M8", [("main.cpp", "    case ESP_RST_PANIC: return \"a crash\";\n", "")],
     "a panic reset no longer waits for a key", "kill"),
    ("M9", [("main.cpp", "    Serial.read();\n    asked = true;", "    Serial.read();")],
     "a host byte no longer asks for a status report", "kill"),
    ("M10", [("main.cpp", "now - app.lastPresentMs >= kMinFrameIntervalMs",
              "now - app.lastPresentMs <= kMinFrameIntervalMs")],
     "frame pacing inverted", "kill"),
    ("M11", [("main.cpp",
              "  statusReport.setDisplay(static_cast<std::uint16_t>(M5.Display.width()),\n"
              "                          static_cast<std::uint16_t>(M5.Display.height()));",
              "  statusReport.setDisplay(static_cast<std::uint16_t>(M5.Display.height()),\n"
              "                          static_cast<std::uint16_t>(M5.Display.width()));")],
     "status lines report the display size swapped", "kill"),
    ("M12", {"before-fix": [("keyboard.cpp", "    ++overflows_;\n    keys_.reset();", "    ++overflows_;")],
             "fixed": [("keyboard.hpp", FIXED_BATCH_RESET, "  return d.overflow;\n")]},
     "a FIFO overflow no longer forgets held keys", "kill"),
    ("M13", [("keyboard.cpp", "digitalRead(kIntPin) == LOW;", "digitalRead(kIntPin) == 2;")],
     "the INT line is never seen asserted, so a stuck INT is never recovered", "kill"),
    ("M14", [("screen.cpp", "reinterpret_cast<const lgfx::rgb565_t*>(frame.data())",
              "reinterpret_cast<const std::uint16_t*>(frame.data())")],
     "frame pushed as byte-swapped RGB565 (wrong colours)", "kill"),
    ("M15", {"before-fix": [("keyboard.cpp", "const auto id = static_cast<std::uint8_t>(t.y * kColumns + t.x);",
                             "const auto id = static_cast<std::uint8_t>(t.x * kColumns + t.y);")],
             "fixed": [("keyboard.hpp", "const auto id = static_cast<std::uint8_t>(t.y * kKeyColumns + t.x);",
                        "const auto id = static_cast<std::uint8_t>(t.x * kKeyColumns + t.y);")]},
     "key ids as x * 14 + y: still unique (x < 14, y < 4), so the same behaviour", "equivalent"),
    ("M16", [("main.cpp", "constexpr std::uint32_t kSdHz = 10'000'000;",
              "constexpr std::uint32_t kSdHz = 80'000'000;")],
     "SD clock far too fast (electrical, not modelled)", "blind"),
    ("X1", [("main.cpp", GPIO_LATCH, "  digitalWrite(kLoraNss, HIGH);\n")],
     "the classic digitalWrite(HIGH) before pinMode: ignored for an unconfigured pin, so G5 pulses low", "kill"),
    ("X2", [("keyboard.cpp", REPEAT_LINE, "")],
     "no auto-repeat", "kill"),
    ("X4", [("status_report.cpp",
             "  const auto diff = static_cast<std::int32_t>(nowMs - startMs);\n"
             "  return diff >= 0 && static_cast<std::uint32_t>(diff) >= periodMs;",
             "  return nowMs >= startMs + periodMs;")],
     "status period not wrap-safe: a line on every pass after the wrap", "kill"),
    ("X6", [("sd_storage.cpp",
             "    // FatFs reports a missing file or directory as ENOENT (vfs_fat.c).\n"
             "    result.status = errno == ENOENT ? Status::Missing : Status::Failed;",
             "    result.status = Status::Missing;")],
     "a save that fails to read is reported as no save (the role would start over)", "kill"),
    ("FW3", [("key_translator.cpp",
              "  } else if (event) {\n    // Any other key ends a repeat, as on a desktop keyboard.\n"
              "    repeating_ = false;\n  }\n", "  }\n")],
     "another key no longer ends a held key's repeat", "kill"),
    ("X7", [("sd_storage.cpp",
             "  if (!card_.mounted()) {\n    return result;\n  }\n  const auto rel = belowMount(path);",
             "  const auto rel = belowMount(path);")],
     "SdStorage::read without its unmounted guard. Unreachable here: while unmounted, choosing a role reads "
     "the content first and fails there; host tests (test_sd_storage) cover the guard", "unreachable"),
    # The fix undone, part by part, in a tree that has it.
    ("REV-N2", {"fixed": [("keyboard.hpp", FIXED_BATCH_RESET, "  return d.overflow;\n"),
                          ("keyboard.hpp", FIXED_BATCH_LOOP,
                           "  if (d.overflow) {\n    keys.reset();\n  }\n" + FIXED_BATCH_LOOP)]},
     "held keys forgotten before the batch again, not after", "kill"),
    ("REV-REC", {"fixed": [("tca8418.cpp", FIXED_OVERFLOW_FLAG, OLD_OVERFLOW_FLAG)]},
     "a full FIFO no longer counts as an overflow (only OVR_FLOW_INT)", "kill"),
    # Only the matrix's CFG=0x03 runs see it (the review's FW5). Before #36 the matrix fails
    # already, so the reader with #36 is where it can be killed.
    ("FW5", {"fixed": [("tca8418.cpp", "  if (status != 0 && !bus.write(reg::kIntStat, status)) {",
                        "  if (status != 0 && !bus.write(reg::kIntStat, "
                        "static_cast<std::uint8_t>(status & reg::kIntOverflow))) {")]},
     "INT_STAT only partly cleared: under CFG=0x03 the controller is reset after every burst", "kill"),
    # Candidate fixes, not mutants, in a tree without the fix.
    ("FIX-N2", {"before-fix": [("keyboard.cpp", KEYBOARD_OVERFLOW_BEFORE, ""),
                               ("keyboard.cpp", REPEAT_LINE, KEYBOARD_OVERFLOW_AFTER)]},
     "forget held keys after the batch, not before", "fix"),
    ("FIX-REC", {"before-fix": [("keyboard.cpp", KEYBOARD_OVERFLOW_BEFORE, ""),
                                ("keyboard.cpp", REPEAT_LINE, KEYBOARD_OVERFLOW_AFTER),
                                ("tca8418.cpp", OLD_OVERFLOW_FLAG,
                                 "  d.overflow = (status & reg::kIntOverflow) != 0 || (count & 0x0F) >= reg::kFifoDepth;")]},
     "the recommended fix: overflow = flag or a full FIFO; forget held keys after the batch; no CFG write", "fix"),
]

# What each fix must turn from a failure into a pass, and whether every
# overflow run must then play as its scenario (the matrix passes).
FIXES = {
    "FIX-N2": (["overflow-held-modifier:pass"], False),
    "FIX-REC": (["overflow-held-modifier:pass", "overflow-errata-model:pass", "overflow-matrix:pass"], True),
}

# What the unmutated copy must give, per keyboard version: the results allowed
# for these scenarios (others: pass, xfail or info), and a required start of the
# matrix's detail. run-experiment.sh judges 12, 13 and the matrix by the binary
# alone, as required passes since #36: the reader from before it fails all three.
BASELINES = {
    "before-fix": ({"overflow-held-modifier": ("fail",), "overflow-errata-model": ("fail",),
                    "overflow-matrix": ("fail",)}, ""),
    "fixed": ({"overflow-held-modifier": ("pass",), "overflow-errata-model": ("pass",),
               "overflow-matrix": ("pass",)}, "12/12"),
}


def detect_version(src_dir):
    def count(fname, text):
        path = os.path.join(src_dir, fname)
        if not os.path.exists(path):
            return 0
        with open(path) as f:
            return f.read().count(text)

    found = {v: [count(f, t) for f, t in marks] for v, marks in KEYBOARD_VERSIONS.items()}
    matches = [v for v, counts in found.items() if all(c == 1 for c in counts)]
    partial = [v for v, counts in found.items() if any(counts)]
    if len(matches) == 1 and partial == matches:
        return matches[0]
    raise SystemExit(f"mutation-check: the keyboard reader in {src_dir} matches neither known version "
                     f"(occurrences of each version's anchors: {found}); update KEYBOARD_VERSIONS and the mutants")


def edits_for(edits, version):
    """A mutant's edits for this keyboard version, or None when it has no form for it."""
    if isinstance(edits, dict):
        return edits.get(version)
    return edits


def anchor_problems(src_dir, version, only=()):
    """Each selected mutant's edits applied in memory, in order, as apply() would: one line per
    edit whose original text doesn't occur exactly once. Empty when every mutant fits."""
    problems = []
    for mid, edits, _, _ in MUTANTS:
        edits = edits_for(edits, version)
        if edits is None or (only and mid not in only):
            continue
        texts = {}
        for fname, old, new in edits:
            if fname not in texts:
                path = os.path.join(src_dir, fname)
                texts[fname] = ""
                if os.path.exists(path):
                    with open(path) as f:
                        texts[fname] = f.read()
            n = texts[fname].count(old)
            if n != 1:
                problems.append(f"{mid}: the original text occurs {n} times in {fname}")
                break
            texts[fname] = texts[fname].replace(old, new)
    return problems


def apply(src_dir, mid, edits):
    for fname, old, new in edits:
        path = os.path.join(src_dir, fname)
        with open(path) as f:
            text = f.read()
        if text.count(old) != 1:
            raise SystemExit(f"{mid}: the original text occurs {text.count(old)} times in {fname}")
        with open(path, "w") as f:
            f.write(text.replace(old, new))


def restore(pristine, src):
    # copyfile, not copy2: a restored file must look newer than the mutant's
    # object file, or make keeps linking the previous mutant. The whole tree,
    # subdirectories (src/test_hooks/) included.
    for base, _, files in os.walk(pristine):
        dest = os.path.join(src, os.path.relpath(base, pristine))
        os.makedirs(dest, exist_ok=True)
        for name in files:
            shutil.copyfile(os.path.join(base, name), os.path.join(dest, name))


def run(cmd, log):
    with open(log, "w") as f:
        try:
            return subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=RUN_TIMEOUT_S).returncode
        except subprocess.TimeoutExpired:
            f.write(f"\nmutation-check: timed out after {RUN_TIMEOUT_S} s\n")
            return -1


def judge(mid, rc, summary_path, version, base):
    """(outcome, failed, matrix, summary) for one finished build's run. Only a run that
    finished (exit 0 or 1, a readable summary) is classified: anything else is about the
    harness or the host, so a mutant is inconclusive and the unmutated copy fails."""
    summary, why = None, None
    if rc == -1:
        why = f"timed out after {RUN_TIMEOUT_S} s"
    elif rc not in (0, 1):
        why = f"run-experiment.sh exit {rc}"
    elif not os.path.exists(summary_path):
        why = f"exit {rc}, no summary.json"
    else:
        try:
            with open(summary_path) as f:
                summary = json.load(f)
        except (OSError, ValueError) as e:
            why = f"exit {rc}, unreadable summary.json ({e.__class__.__name__})"
        if summary is not None and not (isinstance(summary, dict) and isinstance(summary.get("scenarios"), list)):
            summary, why = None, f"exit {rc}, summary.json has no scenario list"
    if summary is None:
        return ("fail" if mid == "BASE" else "inconclusive"), [f"(the suite did not finish: {why})"], "", None
    if mid != "BASE" and not base:
        return "inconclusive", ["(the unmutated copy did not finish: nothing to compare with)"], "", summary
    return (*classify(mid, summary, version, base), summary)


def classify(mid, summary, version, base):
    """base: the unmutated copy's result per scenario (None for BASE itself)."""
    results = {s["name"]: s["result"] for s in summary["scenarios"]}
    matrix = next((s["detail"] for s in summary["scenarios"] if s["name"] == "overflow-matrix"), "")
    if mid == "BASE":
        allowed, matrix_prefix = BASELINES[version]
        bad = [f"{n}:{r}" for n, r in results.items() if r not in allowed.get(n, ("pass", "xfail", "info"))]
        ok = not bad and matrix.startswith(matrix_prefix)
        return ("pass" if ok else "fail"), bad, matrix
    # A scenario missing on either side counts as a change.
    changed = sorted(f"{n}:{results.get(n, 'missing')}" for n in set(results) | set(base)
                     if results.get(n) != base.get(n))
    if mid.startswith("FIX"):
        want, full_matrix = FIXES[mid]
        ok = changed == sorted(want) and (not full_matrix or matrix.startswith("12/12"))
        return ("fix" if ok else "fix-breaks"), changed, matrix
    if changed and all(results.get(n) == "error" for n in set(results) | set(base) if results.get(n) != base.get(n)):
        return "inconclusive", changed, matrix
    return ("kill" if changed else "survive"), changed, matrix


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--headless", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--only", default="")
    ap.add_argument("--fw-src", default=FW_SRC, help="firmware sources to mutate (copied, never modified)")
    ap.add_argument("--jobs", type=int, default=12, help="parallel build jobs (default 12)")
    args = ap.parse_args()
    if os.path.exists(args.work) and os.listdir(args.work):
        print(f"mutation-check: {args.work} is not empty", file=sys.stderr)
        return 2
    work = os.path.abspath(args.work)
    pristine = os.path.join(work, "pristine")
    src = os.path.join(work, "src")
    build = os.path.join(work, "build")
    fw_src = os.path.abspath(args.fw_src)
    try:
        version = detect_version(fw_src)
    except SystemExit as e:
        print(e, file=sys.stderr)
        return 2
    only = set(filter(None, args.only.split(",")))
    problems = anchor_problems(fw_src, version, only)
    if problems:
        print(f"mutation-check: the mutants don't fit {fw_src} (each edit's original text must occur once):",
              file=sys.stderr)
        for line in problems:
            print(f"  {line}", file=sys.stderr)
        return 2
    shutil.copytree(fw_src, pristine)
    shutil.copytree(fw_src, src)
    cfg = ["cmake", "-S", HERE, "-B", build, "-DCMAKE_BUILD_TYPE=Debug", f"-DFW_SRC_DIR={src}",
           f"-DM5_LIBDEPS_DIR={LIBDEPS}"]
    if run(cfg, os.path.join(work, "configure.log")) != 0:
        print("mutation-check: configure failed", file=sys.stderr)
        return 1
    results = []
    base = {}
    for mid, edits, what, expected in [("BASE", [], "unmutated copy", "pass")] + MUTANTS:
        if only and mid not in only and mid != "BASE":
            continue
        edits = edits_for(edits, version)
        if edits is None:
            continue
        restore(pristine, src)
        apply(src, mid, edits)
        built = run(["cmake", "--build", build, "-j", str(args.jobs)], os.path.join(work, f"{mid}.build.log")) == 0
        outcome, failed, matrix, rc = "stillborn", [], "", None
        if built:
            out = os.path.join(work, f"{mid}.out")
            rc = run([os.path.join(HERE, "run-experiment.sh"), "--native", os.path.join(build, "tandem-fw-native"),
                      "--headless", args.headless, "--out", out, "--instances", "6"],
                     os.path.join(work, f"{mid}.run.log"))
            outcome, failed, matrix, summary = judge(mid, rc, os.path.join(out, "summary.json"), version, base)
            if mid == "BASE" and summary is not None:
                base = {s["name"]: s["result"] for s in summary["scenarios"]}
        as_expected = (outcome == expected
                       or (outcome == "kill" and expected == "pinned")
                       or (outcome == "survive" and expected in ("equivalent", "unreachable", "blind")))
        results.append({"id": mid, "files": sorted({e[0] for e in edits}), "breaks": what, "expected": expected,
                        "outcome": outcome, "runExit": rc, "failedScenarios": failed, "matrix": matrix,
                        "asExpected": as_expected})
        print(f"mutation-check: {mid}: {outcome} (expected {expected}) {failed} {matrix}", file=sys.stderr)
    restore(pristine, src)
    mutants = [r for r in results if r["id"] != "BASE" and not r["id"].startswith("FIX")]
    report = {"version": 1, "evidence": "NATIVE", "firmwareSource": fw_src, "keyboard": version, "results": results,
              "mutants": len(mutants),
              "meaningfulKills": sum(r["outcome"] == "kill" and r["expected"] == "kill" for r in mutants),
              "meaningfulMutants": sum(r["expected"] == "kill" for r in mutants),
              "pinned": sum(r["expected"] == "pinned" for r in mutants),
              "survivedAsExpected": sum(r["outcome"] == "survive" and r["asExpected"] for r in mutants),
              "inconclusive": sum(r["outcome"] == "inconclusive" for r in mutants),
              "allAsExpected": all(r["asExpected"] for r in results)}
    print(json.dumps(report, indent=2))
    return 0 if report["allAsExpected"] else 1


if __name__ == "__main__":
    sys.exit(main())

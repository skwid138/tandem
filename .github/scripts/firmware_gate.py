#!/usr/bin/env python3
"""The conditional firmware gate: build when a change can affect the firmware.

The firmware workflow runs on every pull request and every push to main. Its
`changes` job runs `classify`. Its build job runs only for the decision
"build". Its `firmware gate` job always runs `verdict`. That job is the one
stable check a ruleset can require, without making documentation-only pull
requests wait for a 10-minute build. Its informational `native` job (the
native firmware tests) runs only for the native decision "run".

    firmware_gate.py classify --event EVENT --base SHA --head SHA
    firmware_gate.py verdict --changes RESULT --decision DECISION --build RESULT

classify  Prints `decision=build|skip`, `reason=...`, `native=run|skip` and
          `native_reason=...` (for $GITHUB_OUTPUT), and the changed paths on
          stderr. It is conservative: anything not known to be irrelevant
          builds.
          - A pull request compares its base and head as GitHub's "Files
            changed" does (base...head: from their merge base).
          - A push compares the commit before the push with the new head.
          - Renames are listed as a deletion plus an addition
            (--no-renames), so both paths count.
          - It builds for any event other than pull_request and push, for a
            base that is missing, all zeros or not in the clone (a new branch,
            a force push), for an empty diff, and for any path outside
            SKIP_ONLY.
          - It skips only when every changed path is documentation, adventure
            content or the native harness, which the firmware build never
            reads.
          - The native tests run whenever the firmware builds, and for any
            path they read (NATIVE_READS), whatever the firmware build
            decides: the engine, platform/host and platform/headless (the
            package compiler and the reference), third_party, the firmware,
            the workflow and junit_gate.py; and also adventure content and the
            native harness, which the firmware build never reads: they play
            content/example and content/lighthouse, and they are the native
            harness (NATIVE_ALSO). Documentation alone runs neither.
          - A git failure is an error (exit 2), not a decision.
verdict   Exit 0 only when the decision was made and honoured:
          - the change detection succeeded with "build" or "skip";
          - "build": the build succeeded;
          - "skip": the build was skipped (or, unexpectedly, ran and
            succeeded).
          Anything else, including a cancelled, skipped or failed required
          build, a failed or cancelled detection, or a missing decision, fails.

Tests: python3 -I .github/scripts/test_firmware_gate.py
"""

import argparse
import fnmatch
import re
import subprocess
import sys

# What the firmware build never reads: the build is engine/, firmware/cardputer/,
# third_party/ and the workflow and scripts that drive it. Markdown anywhere
# is documentation (READMEs included). content/ holds adventures, read from
# the SD card at run time, never compiled in. firmware/native-experiment/ is the
# native harness: CMake builds it beside the PlatformIO project, which never
# reads it (platformio.ini, its extra scripts and the engine's library.json name
# nothing there).
SKIP_ONLY = ("docs/*", "*.md", "content/*", "LICENSE", "firmware/native-experiment/*")
# What the native tests read beyond what the firmware build does: the adventures
# they play and the harness itself (its README included, which the suites' unit
# tests don't read but a change there is reviewed against the harness).
NATIVE_ALSO = ("content/*", "firmware/native-experiment/*")
# Everything the native job reads: its CMake build (the engine, platform/host's
# package compiler, platform/headless's tandem-headless, third_party, the
# firmware's sources and the libraries platformio.ini pins), the firmware's
# status_summary.py, the job itself and its report. The native decision is made
# on this list, not on what SKIP_ONLY leaves out, so narrowing the firmware
# build can't stop the native tests. Markdown outside NATIVE_ALSO is
# documentation, as for the build. A new path the native job reads joins it.
NATIVE_READS = NATIVE_ALSO + ("engine/*", "platform/host/*", "platform/headless/*", "third_party/*",
                              "firmware/cardputer/*", ".github/workflows/firmware.yml",
                              ".github/scripts/junit_gate.py")
SHA_RE = re.compile(r"^[0-9a-f]{40}$")
DECISIONS = ("build", "skip")


def skippable(path):
    return any(fnmatch.fnmatchcase(path, pattern) for pattern in SKIP_ONLY)


def native_reads(path):
    """Whether the native job reads this path (NATIVE_READS, less its Markdown outside NATIVE_ALSO)."""
    if any(fnmatch.fnmatchcase(path, pattern) for pattern in NATIVE_ALSO):
        return True
    return not fnmatch.fnmatchcase(path, "*.md") and any(fnmatch.fnmatchcase(path, p) for p in NATIVE_READS)


def decide(paths):
    """("build" or "skip", reason) for these changed paths."""
    if not paths:
        return "build", "no changed paths found: building to be safe"
    relevant = [p for p in paths if not skippable(p)]
    if relevant:
        shown = ", ".join(relevant[:5]) + (f" and {len(relevant) - 5} more" if len(relevant) > 5 else "")
        return "build", f"{len(relevant)} changed path(s) may affect the firmware: {shown}"
    return "skip", f"all {len(paths)} changed path(s) are documentation, adventure content or the native harness"


def decide_native(paths, build_decision):
    """("run" or "skip", reason) for the native tests, given the build's decision."""
    if build_decision == "build":
        return "run", "the firmware builds, so its native tests run too"
    native = [p for p in paths if native_reads(p)]
    if native:
        shown = ", ".join(native[:5]) + (f" and {len(native) - 5} more" if len(native) > 5 else "")
        return "run", f"{len(native)} changed path(s) the native tests read: {shown}"
    return "skip", "no changed path the native tests read"


def git(*args):
    proc = subprocess.run(["git", *args], capture_output=True, text=True)
    return proc.returncode, proc.stdout


class DetectionError(Exception):
    pass


def changed_paths(base, head, three_dot):
    """Changed paths between base and head, or None if base can't be compared."""
    if not SHA_RE.match(base or "") or set(base) == {"0"}:
        return None
    if git("cat-file", "-e", base + "^{commit}")[0] != 0:
        return None
    if git("cat-file", "-e", head + "^{commit}")[0] != 0:
        raise DetectionError(f"the head {head} is not in the clone")
    spec = f"{base}...{head}" if three_dot else f"{base}..{head}"
    code, out = git("diff", "--no-renames", "--name-only", "-z", spec)
    if code != 0:
        raise DetectionError(f"git diff {spec} failed")
    return [p for p in out.split("\0") if p]


def classify(event, base, head):
    if event not in ("pull_request", "push"):
        return "build", f"a {event} run always builds", []
    if not SHA_RE.match(head or ""):
        raise DetectionError(f"no head commit to compare ({head!r})")
    paths = changed_paths(base, head, three_dot=event == "pull_request")
    if paths is None:
        return "build", f"the base {base!r} can't be compared (a new branch or a force push): building", []
    decision, reason = decide(paths)
    return decision, reason, paths


def verdict(changes, decision, build):
    """(ok, message) for the aggregate check."""
    if changes != "success":
        return False, f"the change detection did not succeed ({changes or 'no result'})"
    if decision not in DECISIONS:
        return False, f"the change detection gave no decision ({decision!r})"
    if decision == "build":
        if build == "success":
            return True, "the firmware build was required and succeeded"
        return False, f"the firmware build was required and is {build or 'missing'}"
    if build == "skipped":
        return True, "no firmware build was needed"
    if build == "success":
        return True, "no firmware build was needed; it ran anyway and succeeded"
    return False, f"no firmware build was needed, but it is {build or 'missing'}"


def main(argv=None):
    parser = argparse.ArgumentParser(description="The conditional firmware gate (see the module docstring).")
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("classify")
    p.add_argument("--event", required=True)
    p.add_argument("--base", default="")
    p.add_argument("--head", required=True)
    p = sub.add_parser("verdict")
    p.add_argument("--changes", default="")
    p.add_argument("--decision", default="")
    p.add_argument("--build", default="")
    args = parser.parse_args(argv)
    if args.command == "classify":
        try:
            decision, reason, paths = classify(args.event, args.base, args.head)
        except DetectionError as e:
            print(f"firmware_gate: error: {e}", file=sys.stderr)
            return 2
        native, native_reason = decide_native(paths, decision)
        for path in paths:
            mark = "BUILD " if not skippable(path) else ("NATIVE" if native_reads(path) else "skip  ")
            print(f"  {mark} {path}", file=sys.stderr)
        # One line each: a path with a newline in it must not add an output.
        print(f"decision={decision}")
        print("reason=" + re.sub(r"[\x00-\x1f\x7f]", "?", reason))
        print(f"native={native}")
        print("native_reason=" + re.sub(r"[\x00-\x1f\x7f]", "?", native_reason))
        return 0
    ok, message = verdict(args.changes, args.decision, args.build)
    print(f"firmware gate: {'pass' if ok else 'FAIL'}: {message}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

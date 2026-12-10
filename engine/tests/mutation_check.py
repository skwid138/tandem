#!/usr/bin/env python3
"""Targeted mutation check of the save/load guards (CLAUDE.md, "Engineering").

Exports the committed tree (git HEAD) into a scratch directory, then breaks
one guarded condition at a time, rebuilds and runs the engine tests. A
mutant must be "killed" (some test fails). The repository itself is never
modified.

Usage (standard library only; needs git, cmake and a C++17 compiler):

    python3 -I engine/tests/mutation_check.py <scratch-dir>

Exit status: 0 when every mutant is killed or listed as equivalent, 1 when
one survives, 2 on usage or setup errors. Each anchor must match exactly
once, so a mutant that no longer applies fails loudly instead of passing.
"""

from __future__ import annotations

import io
import os
import subprocess
import sys
import tarfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]

# (id, file, original, mutant, what it breaks)
MUTANTS = [
    ("M1", "engine/src/save.cpp",
     "  if (crc32(data.substr(0, crcStart)) != stored) {",
     "  if (false) {",
     "CRC check skipped"),
    ("M2", "engine/src/save.cpp",
     "  if (crcLine.size() != kCrcLineLength || crcLine.substr(0, 4) != \"crc \" || !parseHex32(crcLine.substr(4), stored)) {",
     "  if (crcLine.size() < kCrcLineLength - 4 || !parseHex32(crcLine.substr(crcLine.size() - 8), stored)) {",
     "CRC line shape not checked"),
    ("M3", "engine/src/save.cpp",
     "    if (newestSlot_ < 0 || record.sequence > newestSequence_) {",
     "    if (newestSlot_ < 0 || record.sequence < newestSequence_) {",
     "load prefers the lower sequence"),
    ("M4", "engine/src/save.cpp",
     "    if (newestSlot_ < 0 || record.sequence > newestSequence_) {",
     "    if (true) {",
     "load ignores the sequence (last valid slot wins)"),
    ("M5", "engine/src/save.cpp",
     "  const int target = newestSlot_ < 0 ? 0 : 1 - newestSlot_;",
     "  const int target = newestSlot_ < 0 ? 0 : newestSlot_;",
     "save overwrites the newest slot"),
    ("M6", "engine/src/save.cpp",
     "  const std::uint64_t sequence = newestSlot_ < 0 ? 1 : newestSequence_ + 1;",
     "  const std::uint64_t sequence = newestSlot_ < 0 ? 1 : newestSequence_;",
     "save doesn't advance the sequence"),
    ("M7", "engine/src/save.cpp",
     "  if (data.substr(0, kHeader.size()) != kHeader) {",
     "  if (data.substr(0, 12) != \"tandem-save \" || data.size() < kHeader.size()) {",
     "format version not checked"),
    ("M8", "engine/src/save.cpp",
     "  if (!lines.field(\"adventure\", v) || v != adventureId) {",
     "  (void)adventureId;\n  if (!lines.field(\"adventure\", v)) {",
     "adventure not checked"),
    ("M9", "engine/src/save.cpp",
     "  if (!lines.field(\"role\", v) || v != roleId) {",
     "  (void)roleId;\n  if (!lines.field(\"role\", v)) {",
     "role not checked"),
    ("M10a", "engine/src/save.cpp",
     "  if (!back.ok()) {\n    return false;\n  }",
     "  if (false) {\n    return false;\n  }",
     "read-back status ignored (a failed read trusted)"),
    ("M10b", "engine/src/save.cpp",
     "  if (!decodeSaveRecord(back.data, adventureId_, roleId_, check) || check.sequence != sequence ||",
     "  if ((decodeSaveRecord(back.data, adventureId_, roleId_, check), false) || check.sequence != sequence ||",
     "read-back decode result ignored"),
    ("M10c", "engine/src/save.cpp",
     "check) || check.sequence != sequence ||",
     "check) ||",
     "read-back sequence not compared"),
    ("M10d", "engine/src/save.cpp",
     "      check.state.scene != canonical.scene || check.state.flags != canonical.flags ||",
     "      check.state.flags != canonical.flags ||",
     "read-back scene not compared"),
    ("M10e", "engine/src/save.cpp",
     "      check.state.scene != canonical.scene || check.state.flags != canonical.flags ||",
     "      check.state.scene != canonical.scene ||",
     "read-back flags not compared"),
    ("M10f", "engine/src/save.cpp",
     "      check.state.items != canonical.items) {",
     "      false) {",
     "read-back items not compared"),
    ("M11", "engine/src/save.cpp",
     "  if (!storage_.write(path, record)) {\n    return false;",
     "  if (!storage_.write(path, record)) {\n    newestSlot_ = target;\n    newestSequence_ = sequence;\n    return false;",
     "bookkeeping advances after a failed write"),
    ("M12", "engine/src/save.cpp",
     "  if (data.back() != '\\n') {",
     "  if (false) {",
     "final newline (complete record) not checked"),
    ("M13", "engine/src/save.cpp",
     "!parseNames(v, record.state.items) || !lines.atEnd()) {",
     "!parseNames(v, record.state.items)) {",
     "trailing lines accepted"),
    ("M14a", "engine/src/save.cpp",
     "  save(fresh);\n  return true;\n}",
     "  return true;\n}",
     "reset leaves the old progress in the other slot"),
    ("M14b", "engine/src/save.cpp",
     "  save(fresh);\n  return true;\n}",
     "  return save(fresh);\n}",
     "reset reports failure although the fresh state is the newest"),
    ("M15", "engine/src/save.cpp",
     "  return anyFile ? Found::Unreadable : Found::Nothing;",
     "  (void)anyFile;\n  return Found::Nothing;",
     "unreadable saves not reported"),
    ("M16", "engine/src/game.cpp",
     "    if (applyAction(action, state)) {\n      persist();\n    }",
     "    applyAction(action, state);\n    persist();",
     "game saves after actions that change nothing"),
    ("M17", "engine/src/game.cpp",
     "    if (applyAction(action, state)) {\n      persist();\n    }",
     "    applyAction(action, state);",
     "game never saves"),
    ("M19", "engine/src/save.cpp",
     "    if (newestSlot_ < 0 || record.sequence > newestSequence_) {",
     "    if (newestSlot_ < 0 || record.sequence >= newestSequence_) {",
     "equal sequences resolve to the later slot"),
    ("M20", "engine/src/save.cpp",
     "  const int target = newestSlot_ < 0 ? 0 : 1 - newestSlot_;",
     "  const int target = newestSlot_ < 0 ? 1 : 1 - newestSlot_;",
     "the first save goes to slot 1"),
    ("M21", "engine/src/save.cpp",
     "    if (v > (kMaxSequence - digit) / 10) {\n      return false;  // would overflow\n    }\n",
     "",
     "sequence overflow not detected"),
    ("M22", "engine/src/save.cpp",
     "  if (s.empty() || s[0] == '0') {",
     "  if (s.empty()) {",
     "non-canonical sequence (leading zero, zero) accepted"),
    ("M23", "engine/src/save.cpp",
     "    if (!out.empty() && !(out.back() < name)) {",
     "    if (false) {",
     "unsorted or repeated flags and items accepted"),
    ("M24", "engine/src/save.cpp",
     "  if (newestSlot_ >= 0 && newestSequence_ == kMaxSequence) {",
     "  if (false) {",
     "save after the largest sequence writes a record that can't load"),
    ("M25", "engine/src/save.cpp",
     "    std::sort(list->begin(), list->end());\n",
     "",
     "save writes lists in the order given"),
    ("M26", "engine/src/game.cpp",
     "    // whatever the card returns now (review round 1, T4).\n    if (!slots.isFor(adventure.id, info.id)) {",
     "    // whatever the card returns now (review round 1, T4).\n    if (true) {",
     "reload re-reads the slots and drops the bookkeeping"),
    ("M27", "engine/src/game.cpp",
     "      if (!slots.reset(toPortable(role, fresh))) {",
     "      if ((slots.reset(toPortable(role, fresh)), false)) {",
     "a reset that wasn't saved still starts over in memory"),
    ("M28", "engine/src/game.cpp",
     "    if (done) {\n      carried.reset();\n    }",
     "    (void)done;",
     "a reset after a failed reload keeps the old progress in memory"),
    ("M18", "engine/src/save.cpp",
     "  if (!lines.field(\"seq\", v) || !parseSequence(v, record.sequence)) {\n    return false;\n  }",
     "  if (!lines.field(\"seq\", v)) {\n    return false;\n  }\n  if (!parseSequence(v, record.sequence)) {\n    record.sequence = 0;\n  }",
     "an unparsable sequence counts as 0"),
]

# Mutants shown to be equivalent (no input can tell them apart), with why.
# M12 looked equivalent once (a record without its final newline also fails
# the CRC line's length check) but isn't: a final newline replaced by another
# byte leaves a well-formed CRC line, and the single-byte-change test
# catches it.
EQUIVALENT: dict[str, str] = {
    "M10b": "decodeSaveRecord leaves `check` untouched when it fails, so its "
            "sequence stays 0, and the sequence comparison rejects it: the "
            "encoder never writes sequence 0.",
}


def run(cmd: list[str], cwd: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    scratch = Path(sys.argv[1]).resolve()
    src = scratch / "src"
    build = scratch / "build"
    if src.exists():
        print(f"error: {src} exists; use an empty scratch directory", file=sys.stderr)
        return 2
    src.mkdir(parents=True)
    archive = subprocess.run(["git", "-C", str(REPO), "archive", "HEAD"], capture_output=True, check=True).stdout
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        tar.extractall(src, filter="data")
    head = run(["git", "-C", str(REPO), "rev-parse", "--short", "HEAD"], REPO).stdout.strip()

    configure = run(["cmake", "-S", str(src), "-B", str(build), "-DTANDEM_BUILD_SIMULATOR=OFF"], scratch)
    if configure.returncode != 0:
        print(configure.stdout + configure.stderr, file=sys.stderr)
        return 2
    tests = build / "engine" / "tandem_engine_tests"

    # make compares modification times, which leaks one mutant into the next
    # in two ways seen on macOS (GNU Make 3.81, /usr/bin/ar and ranlib): a
    # restored source can look no newer than the object built from its
    # mutant, and a rebuilt object can look no newer than the static library
    # archived a moment before, so the library keeps the mutant's object.
    # Every write therefore gets a strictly increasing time in the future,
    # and the library and test binary are deleted before every build.
    clock = [time.time() + 60]

    def write(path: Path, text: str) -> None:
        path.write_text(text)
        clock[0] += 2
        os.utime(path, (clock[0], clock[0]))

    failing: list[str] = []

    def build_and_test() -> str:
        failing.clear()
        for stale in (build / "engine" / "libtandem_engine.a", tests):
            stale.unlink(missing_ok=True)
        b = run(["cmake", "--build", str(build), "-j", "--target", "tandem_engine_tests"], scratch)
        if b.returncode != 0:
            return "build-failed"
        t = run([str(tests)], scratch)
        for line in t.stdout.splitlines():
            if line.startswith("TEST CASE:") and line[10:].strip() not in failing:
                failing.append(line[10:].strip())
        return "killed" if t.returncode != 0 else "survived"

    baseline = build_and_test()
    if baseline != "survived":
        print(f"error: the unmutated tree must build and pass, got {baseline}", file=sys.stderr)
        return 2

    print(f"Mutation check of {head} (baseline passes)")
    print(f"{'id':4} {'result':12} {'file':22} what it breaks")
    surviving = []
    for mid, rel, original, mutant, what in MUTANTS:
        path = src / rel
        text = path.read_text()
        if text.count(original) != 1:
            print(f"error: {mid}: anchor found {text.count(original)} times in {rel}", file=sys.stderr)
            return 2
        write(path, text.replace(original, mutant))
        try:
            result = build_and_test()
        finally:
            write(path, text)
        if result == "survived" and mid in EQUIVALENT:
            result = "equivalent"
        elif result == "survived":
            surviving.append(mid)
        print(f"{mid:4} {result:12} {Path(rel).name:22} {what}")
        if failing:
            shown = "; ".join(failing[:3]) + (f"; +{len(failing) - 3} more" if len(failing) > 3 else "")
            print(f"     by: {shown}")
    # Every file is restored: the tree must pass again, or a mutant leaked.
    final = build_and_test()
    print(f"restored tree: {'passes' if final == 'survived' else final}")
    if final != "survived":
        return 2
    for mid, why in EQUIVALENT.items():
        print(f"note: {mid} is equivalent: {why}")
    if surviving:
        print(f"SURVIVED: {', '.join(surviving)}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

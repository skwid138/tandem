#!/usr/bin/env python3
"""Targeted mutation check of factory_backup.py's evidence-location rule (not run by CI: it takes minutes).

First the unmodified copy must pass, or nothing is reported (a failing suite would make every
mutant look killed: say, a TMPDIR inside a checkout). Each mutant is then one or more exact text
replacements in a scratch copy of this folder; the copy's test_factory_backup.py runs, and the
mutant is killed if a test fails. Mutants marked equivalent
change only a diagnostic or a case no caller can reach, with the reason given. Exit 0 when every other
mutant is killed.

Covers the predicates it mutates (git_work_tree, location_problems, the location checks of verify,
require and outside), not the program's correctness. Added with the final review of 2026-12-12 (H1, H2
and the reviews of their fix); docs/reviews/2026-12-12-hardware-readiness.md has the results.

Run: python3 -I firmware/cardputer/scripts/mutate_factory_backup.py
"""

import concurrent.futures
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent

VERIFY_LIST = ('problems += location_problems((("target record", args.target), ("backup image", args.image),\n'
               '                                   ("backup record", out)))')
REQUIRE_LIST = ('problems = location_problems((("target record", args.target), ("backup image", args.image),\n'
                '                                  ("backup record", args.record)))')
REQUIRE_FIRST = REQUIRE_LIST + "\n    if problems:\n        result[\"refusals\"] = problems\n        return result\n"
PLACE = "place = Path(os.path.realpath(Path(*parts[:i])))"
PREFIXES = "for i in range(1, len(parts) + 1):"
FOLDERS = "for folder in (place, *place.parents):"
RELATIVE = "os.path.join(os.getcwd(), path)"
GIT = 'if os.path.exists(folder / ".git"):'
LOOP_PARTS = "parts = Path(path if os.path.isabs(path) else os.path.join(os.getcwd(), path)).parts"
# Path.exists and os.path.exists agree from Python 3.13; before, Path.exists raised on EACCES.
PATH_EXISTS_WHY = ("Path.exists answers as os.path.exists from Python 3.13; run with /usr/bin/python3 (3.9) to kill it"
                   if sys.version_info >= (3, 13) else None)

# name: ([(old, new), ...], why it is equivalent or None)
MUTANTS = {
    "G1 links never resolved": ([(PLACE, "place = Path(*parts[:i])")], None),
    "G2 only the whole path": ([(PREFIXES, "for i in range(len(parts), len(parts) + 1):")], None),
    "G3 never the whole path (a linked file)": ([(PREFIXES, "for i in range(1, len(parts)):")], None),
    "G4 a relative path taken from /": ([(RELATIVE, 'os.path.join("/", path)')], None),
    "G5 parents never searched": ([(FOLDERS, "for folder in (place,):")], None),
    "G6 the folder itself never searched": ([(FOLDERS, "for folder in place.parents:")], None),
    "G7 a .git file not recognised": ([(GIT, 'if os.path.isdir(folder / ".git"):')], None),
    "G8 a dangling .git link counted": ([(GIT, 'if os.path.lexists(folder / ".git"):')], None),
    "G10 .. collapsed before the links": ([(LOOP_PARTS, "parts = Path(os.path.abspath(path)).parts")], None),
    "G11 the last folder's own .git never checked": (
        [(FOLDERS, "for folder in ((place, *place.parents) if i < len(parts) else place.parents):")], None),
    "G12 Path.exists": ([(GIT, 'if (folder / ".git").exists():')], PATH_EXISTS_WHY),
    "G9 the verdict inverted": ([("        tree = git_work_tree(path)\n        if tree:",
                                  "        tree = git_work_tree(path)\n        if not tree:")], None),
    "V1 verify: target record not checked": ([(VERIFY_LIST, VERIFY_LIST.replace('("target record", args.target), ', ''))], None),
    "V2 verify: image not checked": ([(VERIFY_LIST, VERIFY_LIST.replace('("backup image", args.image),', ''))], None),
    "V3 verify: record not checked": ([(VERIFY_LIST, VERIFY_LIST.replace('("backup record", out)', ''))], None),
    "V4 verify: location problems dropped": ([(VERIFY_LIST, VERIFY_LIST.replace("problems += ", ""))], None),
    "V5 verify: location checked only if the image is fine": (
        [(VERIFY_LIST, VERIFY_LIST.replace("problems += location_problems(", "problems += [] if problems else location_problems("))],
        "verify refuses either way (exit 1, nothing recorded); only the list of reasons is shorter"),
    "R1 require: target record not checked": ([(REQUIRE_LIST, REQUIRE_LIST.replace('("target record", args.target), ', ''))], None),
    "R2 require: image not checked": ([(REQUIRE_LIST, REQUIRE_LIST.replace('("backup image", args.image),', ''))], None),
    "R3 require: record not checked": ([(REQUIRE_LIST, REQUIRE_LIST.replace('("backup record", args.record)', ''))], None),
    "R4 require: location refusal ignored": ([(REQUIRE_FIRST, REQUIRE_FIRST.replace("    if problems:", "    if False:"))], None),
    "R5 require: the record checked in place of the image": (
        [(REQUIRE_LIST, REQUIRE_LIST.replace('("backup image", args.image)', '("backup image", args.record)'))], None),
    "R6 require: location checked after the contents": (
        [(REQUIRE_FIRST + "    try:", "try:"), ("    if problems:\n        result[\"refusals\"] = problems\n        return result\n"
                               "    result.update(ok=True",
                               "    problems += " + REQUIRE_LIST.split("= ", 1)[1] + "\n    if problems:\n"
                               "        result[\"refusals\"] = problems\n        return result\n    result.update(ok=True")],
        None),
    "O1 outside: always ok": ([('result["ok"] = not result["refusals"]', 'result["ok"] = True')], None),
    "O3 outside: relative paths accepted": ([("if not os.path.isabs(path):", "if False:")], None),
    "O4 outside: -h prints help": ([('add_parser("outside", add_help=False,', 'add_parser("outside", add_help=True,')],
                                   None),
    "O2 outside: only the first path": ([('("folder", path) for path in args.paths)',
                                         '("folder", path) for path in args.paths[:1])')], None),
}


def run(name, replacements, work):
    folder = work / name.split()[0]
    shutil.copytree(HERE, folder, ignore=shutil.ignore_patterns("__pycache__"))
    target = folder / "factory_backup.py"
    text = target.read_text()
    for old, new in replacements:
        if text.count(old) != 1:
            return name, None, [f"the original text occurs {text.count(old)} times: update this harness"]
        text = text.replace(old, new)
    target.write_text(text)
    proc = subprocess.run([sys.executable, "-I", str(folder / "test_factory_backup.py")], capture_output=True,
                          text=True, timeout=900)
    failing = [line for line in proc.stderr.splitlines() if line.startswith(("FAIL:", "ERROR:"))]
    if proc.returncode != 0 and not failing:  # the tests never ran: the mutant itself is broken
        return name, None, [proc.stderr.strip().splitlines()[-1] if proc.stderr.strip() else "no output"]
    return name, proc.returncode != 0, failing


def main():
    with tempfile.TemporaryDirectory() as tmp, concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        _, failed, lines = run("baseline (unmodified)", [], Path(tmp))
        if failed is not False:
            print(f"BASELINE FAILING: the unmodified tests don't pass here ({lines[:3]}); nothing reported")
            return 2
        results = list(pool.map(lambda item: run(item[0], item[1][0], Path(tmp)), MUTANTS.items()))
    killed = survived = equivalent = broken = 0
    for name, was_killed, lines in results:
        why = MUTANTS[name][1]
        if was_killed is None:
            broken += 1
            print(f"BROKEN    {name}: {lines[0]}")
        elif was_killed:
            killed += 1
            print(f"killed    {name} ({len(lines)} failing)")
        elif why:
            equivalent += 1
            print(f"equivalent {name}: {why}")
        else:
            survived += 1
            print(f"SURVIVED  {name}")
    print(f"{len(results)} mutants: {killed} killed, {equivalent} equivalent, {survived} survived, {broken} broken")
    return 0 if survived == broken == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

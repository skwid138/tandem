#!/usr/bin/env python3
"""Targeted mutation check of the clue-reference predicates (issue #3).

Covers the checks on `clue` and `derived_from` in both places that judge
them: the validator (tools/validate: parse_clue, the role-file checks and the
cross-role checks) and the engine loader (engine/src/loader.cpp:
checkReference, checkClue, checkDerivedFrom). It says nothing about the rest
of either program; engine/tests/mutation_check.py covers the save guards.

Exports the committed tree (git HEAD) into a scratch directory, then breaks
one guarded condition at a time and runs that side's tests: pytest for a
validator mutant, the engine test binary for a loader mutant. A mutant must
be "killed" (some test fails, a crash included). The repository itself is
never modified.

Usage (standard library only; needs git, uv, cmake and a C++17 compiler;
uv runs pytest offline from its cache):

    python3 -I engine/tests/clue_mutation_check.py <scratch-dir>

Exit status: 0 when every mutant is killed or listed as equivalent, 1 when
one survives, 2 on usage or setup errors. Each anchor must match exactly
once, so a mutant that no longer applies fails loudly instead of passing.
"""

# The anchors are verbatim source lines, some longer than the line limit.
# ruff: noqa: E501

from __future__ import annotations

import io
import os
import subprocess
import sys
import tarfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
VALIDATOR = "tools/validate/src/tandem_validate/"
LOADER = "engine/src/loader.cpp"

# (id, file, original, mutant, what it breaks)
MUTANTS = [
    # The reference form, shared by clue and derived_from (model.parse_clue).
    ("V1", VALIDATOR + "model.py",
     "    if len(parts) == 2:",
     "    if len(parts) >= 2:",
     "three-part references other than role:item:x read as scenes"),
    ("V2", VALIDATOR + "model.py",
     '    elif len(parts) == 3 and parts[1] == "item":',
     "    elif len(parts) == 3:",
     "any middle word makes an item reference"),
    ("V3", VALIDATOR + "model.py",
     "    if not rules.is_identifier(role) or not rules.is_identifier(target):",
     "    if not rules.is_identifier(target):",
     "role part not checked"),
    ("V4", VALIDATOR + "model.py",
     "    if not rules.is_identifier(role) or not rules.is_identifier(target):",
     "    if not rules.is_identifier(role):",
     "scene or item part not checked"),
    # Role file: keys, clue form, derived_from shape, the clue/derived_from conflict.
    ("V5", VALIDATOR + "role_file.py",
     '    "clue",\n    "derived_from",\n)',
     '    "clue",\n)',
     "derived_from is an unknown key"),
    ("V6", VALIDATOR + "role_file.py",
     '_PROMPT_ONLY = ("answers", "max_length", "wrong_text", "clue", "derived_from")',
     '_PROMPT_ONLY = ("answers", "max_length", "wrong_text", "clue")',
     "derived_from without a prompt not warned"),
    ("V7", VALIDATOR + "role_file.py",
     "        if clue is not None and parse_clue(clue) is None:",
     "        if False:",
     "malformed clue not reported"),
    ("V8", VALIDATOR + "role_file.py",
     '        if "clue" in action and "derived_from" in action:',
     "        if False:",
     "clue with derived_from accepted"),
    ("V9", VALIDATOR + "role_file.py",
     '        if "clue" in action and "derived_from" in action:',
     '        if "clue" in action or "derived_from" in action:',
     "either key alone reported as a conflict"),
    ("V10", VALIDATOR + "role_file.py",
     '    if "derived_from" not in action:\n        return []',
     "    if False:\n        return []",
     "absent derived_from read anyway"),
    ("V11", VALIDATOR + "role_file.py",
     "    if not isinstance(value, list):",
     "    if False:",
     "derived_from that is not a list accepted"),
    ("V12", VALIDATOR + "role_file.py",
     '    if not value:\n        reader.error(\n            "field-empty",',
     '    if False:\n        reader.error(\n            "field-empty",',
     "empty derived_from accepted"),
    ("V13", VALIDATOR + "role_file.py",
     "        if not isinstance(ref, str):",
     "        if False:",
     "non-text derived_from entry accepted"),
    ("V14", VALIDATOR + "role_file.py",
     "        if parsed is None:\n            _report_clue_format(ref",
     "        if False:\n            _report_clue_format(ref",
     "malformed derived_from entry not reported"),
    # Cross-role checks: which actions are checked, existence, the literal check, warnings.
    ("V15", VALIDATOR + "crosscheck.py",
     "            if action.clue is not None and action.answers:",
     "            if action.clue is not None:",
     "literal check runs on a prompt without valid answers"),
    ("V16", VALIDATOR + "crosscheck.py",
     "            if action.derived_from:",
     "            if True:",
     "derived check runs on every action"),
    ("V17", VALIDATOR + "crosscheck.py",
     "    if target_role.id == role.id:",
     "    if False:",
     "literal clue into the same role not warned"),
    ("V18", VALIDATOR + "crosscheck.py",
     "    if not any(n and n in haystack for n in needles):",
     "    if False:",
     "literal answer never looked for"),
    ("V19", VALIDATOR + "crosscheck.py",
     "    if not any(n and n in haystack for n in needles):",
     "    if not any(n in haystack for n in needles):",
     "an answer with no letters or digits counts as found"),
    ("V20", VALIDATOR + "crosscheck.py",
     "    for i, ref in action.derived_from:\n        _resolve(",
     "    for i, ref in action.derived_from[:1]:\n        _resolve(",
     "only the first derived_from entry resolved"),
    ("V21", VALIDATOR + "crosscheck.py",
     "    if action.derived_from_well_formed and all(ref[0] == role.id for _, ref in action.derived_from):",
     "    if action.derived_from_well_formed and any(ref[0] == role.id for _, ref in action.derived_from):",
     "one own-role place in derived_from warns"),
    ("V22", VALIDATOR + "crosscheck.py",
     "    if action.derived_from_well_formed and all(ref[0] == role.id for _, ref in action.derived_from):",
     "    if False:",
     "derived_from wholly in the asking role not warned"),
    ("V23", VALIDATOR + "crosscheck.py",
     "    target_role = roles.get(role_id)",
     "    target_role = roles.get(role.id)",
     "references resolved in the asking role"),
    ("V24", VALIDATOR + "crosscheck.py",
     "    if target_role is None:",
     "    if False:",
     "unknown role not reported"),
    ("V25", VALIDATOR + "crosscheck.py",
     "    if not target_role.loaded:",
     "    if False:",
     "references into an unreadable role file reported as missing"),
    ("V26", VALIDATOR + "crosscheck.py",
     '    if kind == "scene":',
     "    if True:",
     "item references looked up as scenes"),
    ("V27", VALIDATOR + "crosscheck.py",
     "        if scene_target is None:",
     "        if False:",
     "missing scene not reported"),
    ("V28", VALIDATOR + "crosscheck.py",
     "    if item_texts is None:",
     "    if False:",
     "missing item not reported"),
    # Review round 3: misspelt entries and repeats.
    ("V29", VALIDATOR + "crosscheck.py",
     "    if action.derived_from_well_formed and all(ref[0] == role.id for _, ref in action.derived_from):",
     "    if all(ref[0] == role.id for _, ref in action.derived_from):",
     "a misspelt entry also draws the same-role warning"),
    ("V30", VALIDATOR + "role_file.py",
     "            well_formed = False\n            continue",
     "            continue",
     "a non-text entry doesn't count as malformed"),
    ("V31", VALIDATOR + "role_file.py",
     '            _report_clue_format(ref, slot, reader, "The derived_from entry")\n            well_formed = False',
     '            _report_clue_format(ref, slot, reader, "The derived_from entry")',
     "a misspelt entry doesn't count as malformed"),
    ("V32", VALIDATOR + "role_file.py",
     "        elif parsed in first:",
     "        elif False:",
     "a repeated place not warned"),
    # Engine loader.
    ("E1", LOADER,
     "  if (!isIdentifier(roleId) || !isIdentifier(target)) {",
     "  if (!isIdentifier(target)) {",
     "role part's form not checked"),
    ("E2", LOADER,
     "  if (!isIdentifier(roleId) || !isIdentifier(target)) {",
     "  if (!isIdentifier(roleId)) {",
     "scene or item part's form not checked"),
    ("E3", LOADER,
     '  if (target.substr(0, 5) == "item:") {',
     "  if (false) {",
     "item references rejected"),
    ("E4", LOADER,
     "  if (adventure.findRole(roleId) < 0) {",
     "  if ((void)adventure, false) {",
     "unknown role accepted"),
    ("E5", LOADER,
     '  return clue == nullptr || checkReference(c, *t.get("clue"), "clue", where, *clue, adventure);',
     "  (void)adventure;\n  return true;",
     "clue not checked"),
    ("E6", LOADER,
     '  if (t.get("clue") != nullptr) {\n    return c.fail(n, where, "use either',
     '  if (false) {\n    return c.fail(n, where, "use either',
     "clue with derived_from accepted"),
    ("E7", LOADER,
     "  if (arr == nullptr || arr->empty()) {\n    return c.fail(n, where, \"'derived_from'",
     "  if (arr == nullptr) {\n    return c.fail(n, where, \"'derived_from'",
     "empty derived_from accepted"),
    ("E8", LOADER,
     "    if (!el.is_string()) {\n      return c.fail(&el, where, \"'derived_from'",
     "    if (false) {\n      return c.fail(&el, where, \"'derived_from'",
     "non-string derived_from entry not rejected"),
    ("E9", LOADER,
     '    if (!checkReference(c, el, "derived_from", where, el.as_string()->get(), adventure)) {',
     '    if ((checkReference(c, el, "derived_from", where, el.as_string()->get(), adventure), false)) {',
     "a bad derived_from entry's failure ignored"),
    ("E10", LOADER,
     '    if (!checkReference(c, el, "derived_from", where, el.as_string()->get(), adventure)) {\n'
     "      return false;\n    }\n",
     '    if (!checkReference(c, el, "derived_from", where, el.as_string()->get(), adventure)) {\n'
     "      return false;\n    }\n    break;\n",
     "only the first derived_from entry checked"),
    ("E11", LOADER,
     "  return checkClue(c, t, where, adventure) && checkDerivedFrom(c, t, where, adventure);",
     "  return checkClue(c, t, where, adventure) && (true || checkDerivedFrom(c, t, where, adventure));",
     "derived_from not checked"),
    ("E12", LOADER,
     '"wrong_text", "clue", "derived_from"};',
     '"wrong_text", "clue"};',
     "derived_from is an unknown key"),
    ("E13", LOADER,
     "  const std::string_view roleId = s.substr(0, colon == std::string_view::npos ? 0 : colon);",
     "  const std::string_view roleId = s.substr(0, colon == std::string_view::npos ? s.size() : colon);",
     "a reference without ':' keeps its whole text as the role"),
]

# Mutants shown to be equivalent (no input can tell them apart), with why.
EQUIVALENT: dict[str, str] = {
    "E13": "without a ':' the target is empty, so the identifier check rejects "
           "the reference with the same message whatever the role part holds.",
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
    archive = subprocess.run(
        ["git", "-C", str(REPO), "archive", "HEAD"], capture_output=True, check=True
    ).stdout
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        tar.extractall(src, filter="data")
    head = run(["git", "-C", str(REPO), "rev-parse", "--short", "HEAD"], REPO).stdout.strip()

    configure = run(
        ["cmake", "-S", str(src), "-B", str(build), "-DTANDEM_BUILD_SIMULATOR=OFF"], scratch
    )
    if configure.returncode != 0:
        print(configure.stdout + configure.stderr, file=sys.stderr)
        return 2
    tests = build / "engine" / "tandem_engine_tests"
    validate_dir = src / "tools" / "validate"

    # make compares modification times; see engine/tests/mutation_check.py.
    # Every write gets a strictly increasing time in the future, and the
    # library and test binary are deleted before every build.
    clock = [time.time() + 60]

    def write(path: Path, text: str) -> None:
        path.write_text(text)
        clock[0] += 2
        os.utime(path, (clock[0], clock[0]))

    def engine_tests() -> str:
        for stale in (build / "engine" / "libtandem_engine.a", tests):
            stale.unlink(missing_ok=True)
        b = run(["cmake", "--build", str(build), "-j", "--target", "tandem_engine_tests"], scratch)
        if b.returncode != 0:
            return "build-failed"
        return "killed" if run([str(tests)], scratch).returncode != 0 else "survived"

    def validator_tests() -> str:
        t = run(
            ["uv", "run", "--frozen", "--offline", "pytest", "-q", "-x", "-p", "no:cacheprovider"],
            validate_dir,
        )
        return "killed" if t.returncode != 0 else "survived"

    for name, check in (("engine", engine_tests), ("validator", validator_tests)):
        if check() != "survived":
            print(f"error: the unmutated {name} tests must pass", file=sys.stderr)
            return 2

    print(f"Clue-predicate mutation check of {head} (baselines pass)")
    print(f"{'id':4} {'result':12} {'file':14} what it breaks")
    surviving = []
    for mid, rel, original, mutant, what in MUTANTS:
        path = src / rel
        text = path.read_text()
        if text.count(original) != 1:
            print(
                f"error: {mid}: anchor found {text.count(original)} times in {rel}",
                file=sys.stderr,
            )
            return 2
        write(path, text.replace(original, mutant))
        result = engine_tests() if rel == LOADER else validator_tests()
        write(path, text)
        if result == "survived" and mid in EQUIVALENT:
            result = "equivalent"
        elif result == "survived":
            surviving.append(mid)
        print(f"{mid:4} {result:12} {Path(rel).name:14} {what}")
        if result == "build-failed":
            print(f"error: {mid} does not compile; fix the mutant", file=sys.stderr)
            return 2
    for mid, why in EQUIVALENT.items():
        print(f"  {mid} is equivalent: {why}")
    if surviving:
        print(f"SURVIVED: {', '.join(surviving)}")
        return 1
    print("All mutants killed or equivalent.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

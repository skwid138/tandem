#!/usr/bin/env python3
"""Fails unless every test in a JUnit XML report ran and passed.

CI runs this after CTest (--output-junit) and pytest (--junitxml). Neither tool
fails on its own when a test is skipped: CTest exits 0 when a test is skipped
or disabled, and pytest exits 0 with skipped tests. This gate turns a skipped,
disabled or missing test into a failed job, and writes what ran, and what this
job deliberately leaves to other jobs, to the job summary.

    junit_gate.py REPORT [--title TEXT] [--require NAME]... [--doctest NAME]...
                  [--note TEXT]...

A test passes only if the report shows that it ran and nothing else: no
failure, error or skipped element, and, for CTest, the status "run". A status
the gate doesn't know counts as not run, so a format change fails closed.
doctest's summary line in a test's output is read too, so a doctest case
skipped inside a passing CTest test also fails the gate, and so does a summary
that ran no test case or that the gate can't read in full (doctest's
--no-skipped-summary drops the skipped count). A test named with --doctest must
also show that summary: doctest's --minimal prints nothing on success, which
would otherwise pass unseen. CTest keeps only the first 1024 bytes of a passing
test's output unless it runs with --test-output-size-passed, so CI raises that
limit; a truncated output is marked in the summary.

Exit codes: 0 every test ran and passed and every required test is present;
1 otherwise; 2 usage error; 5 the report can't be read or parsed.
Standard library only (Python 3.9 or newer), so it runs on any runner.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass

PASSED, FAILED, NOT_RUN = "passed", "failed", "not run"

# doctest prints this once per run of a test binary (doctest 2.4.11,
# ConsoleReporter::test_run_end).
_DOCTEST = re.compile(
    r"\[doctest\] test cases:\s*(\d+)\s*\|\s*(\d+) passed\s*\|\s*(\d+) failed\s*\|\s*(\d+) skipped"
)
_DOCTEST_MARKER = re.compile(r"\[doctest\] test cases:")
# CTest's marker for output cut at --test-output-size-passed/-failed.
_TRUNCATED = "This part of the test output was removed"
# More rows than this go into a collapsed list in the job summary.
_SUMMARY_ROWS = 25
_DETAIL_CHARS = 160


@dataclass
class Case:
    name: str
    label: str
    outcome: str
    seconds: str
    detail: str
    doctest: bool


def _doctest(output: str) -> tuple[str, str] | None:
    """(outcome, detail) from doctest's summary lines, or None without any."""
    markers = len(_DOCTEST_MARKER.findall(output))
    counts = [tuple(int(n) for n in m) for m in _DOCTEST.findall(output)]
    if markers == 0:
        return None
    if len(counts) != markers:
        return NOT_RUN, "doctest: a summary line without the full counts (passed, failed, skipped)"
    total, _, failed, skipped_cases = (sum(c[i] for c in counts) for i in range(4))
    if failed:
        return FAILED, f"doctest: {failed} of {total} test cases failed"
    if skipped_cases:
        return NOT_RUN, f"doctest: {skipped_cases} of {total} test cases skipped"
    if any(run[0] == 0 for run in counts):
        return NOT_RUN, "doctest: a run with no test case"
    return PASSED, f"doctest: {total} test cases"


def _first_line(text: str) -> str:
    line = text.strip().splitlines()[0] if text.strip() else ""
    return line if len(line) <= _DETAIL_CHARS else line[: _DETAIL_CHARS - 3] + "..."


def _classify(case: ET.Element) -> tuple[str, str]:
    """Returns (outcome, detail) for one <testcase>."""
    for tag in ("failure", "error"):
        child = case.find(tag)
        if child is not None:
            return FAILED, _first_line(child.get("message") or "") or tag
    status = case.get("status")
    if status == "fail":
        return FAILED, "failed"
    skipped = case.find("skipped")
    if skipped is not None:
        return NOT_RUN, _first_line(skipped.get("message") or "") or "skipped"
    if status is not None and status != "run":
        return NOT_RUN, f"status {status}"
    output = case.findtext("system-out") or ""
    inner = _doctest(output)
    if inner is not None:
        return inner
    if _TRUNCATED in output:
        return PASSED, "output truncated by CTest: inner counts unknown"
    return PASSED, ""


def _declared(root: ET.Element) -> tuple[int | None, int]:
    """The suites' own counts: (tests or None if not stated, non-passing)."""
    tests: int | None = 0
    non_passing = 0
    for suite in root.iter("testsuite"):
        stated = suite.get("tests")
        if stated is None or tests is None:
            tests = None
        else:
            tests += int(stated)
        for attribute in ("failures", "errors", "skipped", "disabled"):
            non_passing += int(suite.get(attribute) or 0)
    return tests, non_passing


def _seconds(case: ET.Element) -> str:
    try:
        return f"{float(case.get('time') or ''):.2f}"
    except ValueError:
        return ""


def _label(case: ET.Element) -> str:
    name = case.get("name") or "(unnamed)"
    classname = case.get("classname")
    if classname and classname != name:
        return f"{classname}::{name}"
    return name


def evaluate(
    root: ET.Element, required: list[str], doctests: list[str] | None = None
) -> tuple[list[Case], list[str]]:
    """Returns every test case and the problems that fail the gate."""
    doctests = doctests or []
    cases = []
    for element in root.iter("testcase"):
        outcome, detail = _classify(element)
        output = element.findtext("system-out") or ""
        cases.append(
            Case(
                element.get("name") or "",
                _label(element),
                outcome,
                _seconds(element),
                detail,
                bool(_DOCTEST.search(output)),
            )
        )
    problems = []
    if not cases:
        problems.append("the report contains no tests")
    for case in cases:
        if case.outcome != PASSED:
            problems.append(f"{case.label}: {case.outcome} ({case.detail})")
    names = {case.name for case in cases}
    for name in [*required, *doctests]:
        if name not in names:
            problems.append(f"{name}: required, but not in the report (not registered or not run)")
    for case in cases:
        if case.name in doctests and case.outcome == PASSED and not case.doctest:
            problems.append(
                f"{case.label}: no doctest summary in its output (run with --minimal, or lost)"
            )
    if cases and not problems:
        # Everything looks passed: make sure the report's own counts agree.
        tests, non_passing = _declared(root)
        if non_passing:
            problems.append(
                f"the report counts {non_passing} failed, skipped or disabled tests "
                "that the gate could not identify"
            )
        if tests is not None and tests != len(cases):
            problems.append(f"the report says {tests} tests but lists {len(cases)}")
    return cases, problems


def _escape_annotation(text: str) -> str:
    return text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def _escape_property(text: str) -> str:
    return _escape_annotation(text).replace(":", "%3A").replace(",", "%2C")


def _cell(text: str) -> str:
    return text.replace("|", "\\|").replace("\n", " ")


def _markdown(title: str, cases: list[Case], problems: list[str], notes: list[str]) -> str:
    counts = {o: sum(1 for c in cases if c.outcome == o) for o in (PASSED, FAILED, NOT_RUN)}
    verdict = "fail" if problems else "pass"
    lines = [
        f"### {title}",
        "",
        f"**{len(cases)} tests: {counts[PASSED]} passed, {counts[FAILED]} failed, "
        f"{counts[NOT_RUN]} skipped or not run.** Gate: {verdict}.",
        "",
    ]
    if problems:
        lines += ["Problems:", ""] + [f"- {_cell(p)}" for p in problems] + [""]
    if notes:
        lines += ["Not run in this job, on purpose:", ""] + [f"- {_cell(n)}" for n in notes]
        lines.append("")
    rows = ["| Test | Result | Seconds | Detail |", "|---|---|---|---|"]
    for case in cases:
        cells = (f"`{_cell(case.label)}`", case.outcome, case.seconds, _cell(case.detail))
        rows.append("| " + " | ".join(cells) + " |")
    if len(cases) > _SUMMARY_ROWS:
        lines += ["<details><summary>Every test</summary>", "", *rows, "", "</details>"]
    else:
        lines += rows
    return "\n".join(lines) + "\n\n"


def _text(title: str, cases: list[Case], problems: list[str], notes: list[str]) -> str:
    lines = [f"{title}: {len(cases)} tests"]
    for case in cases:
        detail = f" ({case.detail})" if case.detail else ""
        lines.append(f"  {case.outcome:<8} {case.label}{detail}")
    for note in notes:
        lines.append(f"  not run here, on purpose: {note}")
    for problem in problems:
        lines.append(f"  PROBLEM: {problem}")
    lines.append(f"{title}: gate {'FAILED' if problems else 'passed'}")
    return "\n".join(lines) + "\n"


def _append_summary(markdown: str) -> None:
    path = os.environ.get("GITHUB_STEP_SUMMARY")
    if path:
        with open(path, "a", encoding="utf-8") as summary:
            summary.write(markdown)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Fail unless every test in a JUnit XML report ran and passed."
    )
    parser.add_argument("report", help="JUnit XML file (CTest --output-junit, pytest --junitxml)")
    parser.add_argument("--title", default="Tests", help="heading for the job summary")
    parser.add_argument(
        "--require",
        action="append",
        default=[],
        metavar="NAME",
        help="a test that must be in the report and pass (repeatable)",
    )
    parser.add_argument(
        "--doctest",
        action="append",
        default=[],
        metavar="NAME",
        help="a required test that is a doctest binary: its output must show doctest's summary",
    )
    parser.add_argument(
        "--note",
        action="append",
        default=[],
        metavar="TEXT",
        help="something this job deliberately doesn't run, and where it runs (repeatable)",
    )
    args = parser.parse_args(argv)
    annotate = os.environ.get("GITHUB_ACTIONS") == "true"

    try:
        root = ET.parse(args.report).getroot()
    except (OSError, ET.ParseError) as exc:
        message = f"cannot read the test report {args.report}: {exc}"
        print(f"junit_gate: {message}", file=sys.stderr)
        if annotate:
            print(f"::error title={_escape_property(args.title)}::{_escape_annotation(message)}")
        _append_summary(f"### {args.title}\n\n**No test report:** {_cell(message)}\n\n")
        return 5

    cases, problems = evaluate(root, args.require, args.doctest)
    sys.stdout.write(_text(args.title, cases, problems, args.note))
    if annotate:
        for problem in problems:
            print(f"::error title={_escape_property(args.title)}::{_escape_annotation(problem)}")
    _append_summary(_markdown(args.title, cases, problems, args.note))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())

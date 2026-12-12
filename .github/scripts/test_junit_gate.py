"""Tests for junit_gate.py, through its command line.

    python3 -I -m unittest discover -s .github/scripts -p 'test_*.py' -v

The fixtures follow the formats of CTest 4.5 (--output-junit) and pytest 9
(--junitxml), captured from real runs and trimmed. The end-to-end test runs a
real CTest; it skips without cmake on PATH unless REQUIRE_CMAKE=1, which CI sets
so that it can never skip there.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

GATE = Path(__file__).resolve().parent / "junit_gate.py"

CTEST_PASSING = """\
<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="(empty)" tests="2" failures="0" disabled="0" skipped="0" hostname="" time="1">
  <testcase name="tandem_engine_tests" classname="tandem_engine_tests" time="0.77" status="run">
    <properties/>
    <system-out>[doctest] test cases:   142 |   142 passed | 0 failed | 0 skipped
[doctest] Status: SUCCESS!
</system-out>
  </testcase>
  <testcase name="validate_example_content" classname="validate_example_content" time="0.16"
            status="run">
    <properties/>
    <system-out>{"valid": true}</system-out>
  </testcase>
</testsuite>
"""

# CTest's report for a skipped (SKIP_RETURN_CODE), a disabled, a failing and a
# missing-executable test next to a passing one.
CTEST_MIXED = """\
<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="(empty)" tests="5" failures="1" disabled="1" skipped="2" hostname="" time="0">
  <testcase name="ok" classname="ok" time="0.004" status="run">
    <properties/><system-out></system-out>
  </testcase>
  <testcase name="skipped" classname="skipped" time="0.003" status="notrun">
    <skipped message="SKIP_RETURN_CODE=1"/><properties/><system-out></system-out>
  </testcase>
  <testcase name="disabled" classname="disabled" time="0" status="disabled">
    <properties/><system-out>Disabled</system-out>
  </testcase>
  <testcase name="failing" classname="failing" time="0.003" status="fail">
    <failure message="Failed"/><properties/><system-out></system-out>
  </testcase>
  <testcase name="notfound" classname="notfound" time="0" status="notrun">
    <skipped message="Unable to find executable"/><properties/><system-out></system-out>
  </testcase>
</testsuite>
"""

PYTEST_PASSING = """\
<?xml version="1.0" encoding="utf-8"?><testsuites name="pytest tests"><testsuite name="pytest" \
errors="0" failures="0" skipped="0" tests="2" time="0.4" hostname="runner">\
<testcase classname="tests.test_cli" name="test_ok" time="0.002" />\
<testcase classname="tests.test_rules" name="test_rule[a|b]" time="0.001" />\
</testsuite></testsuites>
"""

PYTEST_SKIPPED = """\
<?xml version="1.0" encoding="utf-8"?><testsuites name="pytest tests"><testsuite name="pytest" \
errors="0" failures="0" skipped="1" tests="2" time="0.4" hostname="runner">\
<testcase classname="tests.test_cli" name="test_ok" time="0.002" />\
<testcase classname="tests.test_cli" name="test_unreadable_file" time="0.001">\
<skipped type="pytest.skip" message="root can read everything">skip</skipped></testcase>\
</testsuite></testsuites>
"""

PYTEST_ERROR = """\
<?xml version="1.0" encoding="utf-8"?><testsuites><testsuite name="pytest" errors="1" failures="0" \
skipped="0" tests="1"><testcase classname="tests.test_cli" name="test_setup" time="0.0">\
<error message="failed on setup">trace</error></testcase></testsuite></testsuites>
"""


def ctest_case(status: str, output: str = "") -> str:
    template = textwrap.dedent(
        """\
        <?xml version="1.0" encoding="UTF-8"?>
        <testsuite name="(empty)" tests="1" failures="0" disabled="0" skipped="0">
          <testcase name="t" classname="t" time="0.1" status="{status}">
            <system-out>{output}</system-out>
          </testcase>
        </testsuite>
        """
    )
    return template.format(status=status, output=output)


class GateTest(unittest.TestCase):
    def setUp(self) -> None:
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir)
        self.summary = self.dir / "summary.md"

    def gate(self, report: str | None, *args: str) -> subprocess.CompletedProcess[str]:
        path = self.dir / "report.xml"
        if report is not None:
            path.write_text(report, encoding="utf-8")
        env = {k: v for k, v in os.environ.items() if k != "GITHUB_ACTIONS"}
        env["GITHUB_STEP_SUMMARY"] = str(self.summary)
        return subprocess.run(
            [sys.executable, "-I", str(GATE), str(path), *args],
            capture_output=True,
            text=True,
            env=env,
            check=False,
        )

    def summary_text(self) -> str:
        return self.summary.read_text(encoding="utf-8")

    def test_all_passed_with_required_tests_present_passes(self) -> None:
        result = self.gate(
            CTEST_PASSING,
            "--title",
            "CTest",
            "--require",
            "tandem_engine_tests",
            "--require",
            "validate_example_content",
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("passed   tandem_engine_tests (doctest: 142 test cases)", result.stdout)
        summary = self.summary_text()
        self.assertIn("### CTest", summary)
        self.assertIn("2 tests: 2 passed, 0 failed, 0 skipped or not run.** Gate: pass.", summary)

    def test_skipped_disabled_failed_and_missing_executables_each_fail(self) -> None:
        result = self.gate(CTEST_MIXED)
        self.assertEqual(result.returncode, 1)
        out = result.stdout
        self.assertIn("passed   ok", out)
        self.assertIn("PROBLEM: skipped: not run (SKIP_RETURN_CODE=1)", out)
        self.assertIn("PROBLEM: disabled: not run (status disabled)", out)
        self.assertIn("PROBLEM: failing: failed (Failed)", out)
        self.assertIn("PROBLEM: notfound: not run (Unable to find executable)", out)
        self.assertIn(
            "5 tests: 1 passed, 1 failed, 3 skipped or not run.** Gate: fail.", self.summary_text()
        )

    def test_a_missing_required_test_fails(self) -> None:
        result = self.gate(CTEST_PASSING, "--require", "tandem_font_table_up_to_date")
        self.assertEqual(result.returncode, 1)
        self.assertIn(
            "tandem_font_table_up_to_date: required, but not in the report", result.stdout
        )

    def test_pytest_report_passes_and_escapes_table_cells(self) -> None:
        result = self.gate(PYTEST_PASSING, "--title", "pytest")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("passed   tests.test_cli::test_ok", result.stdout)
        self.assertIn("`tests.test_rules::test_rule[a\\|b]`", self.summary_text())

    def test_pytest_skip_fails(self) -> None:
        result = self.gate(PYTEST_SKIPPED)
        self.assertEqual(result.returncode, 1)
        self.assertIn(
            "tests.test_cli::test_unreadable_file: not run (root can read everything)",
            result.stdout,
        )

    def test_pytest_error_fails(self) -> None:
        result = self.gate(PYTEST_ERROR)
        self.assertEqual(result.returncode, 1)
        self.assertIn("test_setup: failed (failed on setup)", result.stdout)

    def test_a_doctest_case_skipped_inside_a_passing_test_fails(self) -> None:
        output = "[doctest] test cases:  10 |   9 passed | 0 failed | 1 skipped"
        result = self.gate(ctest_case("run", output))
        self.assertEqual(result.returncode, 1)
        self.assertIn("t: not run (doctest: 1 of 10 test cases skipped)", result.stdout)

    def test_a_doctest_failure_inside_a_passing_test_fails(self) -> None:
        output = "[doctest] test cases:  10 |   9 passed | 1 failed | 0 skipped"
        result = self.gate(ctest_case("run", output))
        self.assertEqual(result.returncode, 1)
        self.assertIn("t: failed (doctest: 1 of 10 test cases failed)", result.stdout)

    def test_a_doctest_summary_without_the_skipped_count_fails_closed(self) -> None:
        # doctest --no-skipped-summary ends the line after "failed |".
        output = "[doctest] test cases: 142 | 142 passed | 0 failed |"
        result = self.gate(ctest_case("run", output))
        self.assertEqual(result.returncode, 1)
        self.assertIn("t: not run (doctest: a summary line without the full counts", result.stdout)

    def test_a_doctest_run_with_no_test_case_fails(self) -> None:
        output = "[doctest] test cases: 0 | 0 passed | 0 failed | 0 skipped"
        result = self.gate(ctest_case("run", output))
        self.assertEqual(result.returncode, 1)
        self.assertIn("t: not run (doctest: a run with no test case)", result.stdout)

    def test_an_empty_doctest_run_beside_a_full_one_fails(self) -> None:
        output = (
            "[doctest] test cases: 5 | 5 passed | 0 failed | 0 skipped\n"
            "[doctest] test cases: 0 | 0 passed | 0 failed | 0 skipped"
        )
        result = self.gate(ctest_case("run", output))
        self.assertEqual(result.returncode, 1)
        self.assertIn("doctest: a run with no test case", result.stdout)

    def test_a_declared_doctest_with_its_summary_passes(self) -> None:
        result = self.gate(CTEST_PASSING, "--doctest", "tandem_engine_tests")
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_a_declared_doctest_without_a_summary_fails(self) -> None:
        # doctest --minimal prints nothing when every case passes.
        result = self.gate(ctest_case("run", ""), "--doctest", "t")
        self.assertEqual(result.returncode, 1)
        self.assertIn("t: no doctest summary in its output", result.stdout)

    def test_a_declared_doctest_missing_from_the_report_fails(self) -> None:
        result = self.gate(CTEST_PASSING, "--doctest", "tandem_sim_tests")
        self.assertEqual(result.returncode, 1)
        self.assertIn("tandem_sim_tests: required, but not in the report", result.stdout)

    def test_truncated_output_is_marked_not_failed(self) -> None:
        output = (
            "...\n[This part of the test output was removed since it exceeds the threshold"
            " of 1024 bytes.]"
        )
        result = self.gate(ctest_case("run", output))
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("t (output truncated by CTest: inner counts unknown)", result.stdout)

    def test_a_long_failure_message_is_cut_to_one_line(self) -> None:
        report = PYTEST_ERROR.replace("failed on setup", "first line&#10;second line")
        result = self.gate(report)
        self.assertEqual(result.returncode, 1)
        self.assertIn("test_setup: failed (first line)", result.stdout)
        self.assertNotIn("second line", result.stdout)

    def test_an_unknown_status_fails_closed(self) -> None:
        result = self.gate(ctest_case("pending"))
        self.assertEqual(result.returncode, 1)
        self.assertIn("t: not run (status pending)", result.stdout)

    def test_counts_the_gate_cannot_attribute_fail_closed(self) -> None:
        report = ctest_case("run").replace('skipped="0"', 'skipped="1"')
        result = self.gate(report)
        self.assertEqual(result.returncode, 1)
        self.assertIn("counts 1 failed, skipped or disabled tests", result.stdout)

    def test_a_disabled_count_the_gate_cannot_attribute_fails_closed(self) -> None:
        result = self.gate(ctest_case("run").replace('disabled="0"', 'disabled="1"'))
        self.assertEqual(result.returncode, 1)
        self.assertIn("counts 1 failed, skipped or disabled tests", result.stdout)

    def test_a_fail_status_alone_counts_as_failed(self) -> None:
        result = self.gate(ctest_case("fail"))
        self.assertEqual(result.returncode, 1)
        self.assertIn("t: failed (failed)", result.stdout)

    def test_a_test_count_that_disagrees_fails_closed(self) -> None:
        result = self.gate(ctest_case("run").replace('tests="1"', 'tests="2"'))
        self.assertEqual(result.returncode, 1)
        self.assertIn("the report says 2 tests but lists 1", result.stdout)

    def test_an_empty_report_fails(self) -> None:
        result = self.gate('<testsuite name="x" tests="0"></testsuite>')
        self.assertEqual(result.returncode, 1)
        self.assertIn("the report contains no tests", result.stdout)

    def test_a_missing_report_is_an_io_failure(self) -> None:
        result = self.gate(None, "--title", "CTest")
        self.assertEqual(result.returncode, 5)
        self.assertIn("cannot read the test report", result.stderr)
        self.assertIn("**No test report:**", self.summary_text())

    def test_a_malformed_report_is_an_io_failure(self) -> None:
        result = self.gate("<testsuite><testcase")
        self.assertEqual(result.returncode, 5)

    def test_notes_name_what_the_job_leaves_to_others(self) -> None:
        result = self.gate(CTEST_PASSING, "--note", "desktop simulator: built in another job")
        self.assertEqual(result.returncode, 0)
        self.assertIn("not run here, on purpose: desktop simulator", result.stdout)
        self.assertIn("- desktop simulator: built in another job", self.summary_text())

    def test_github_annotations_are_escaped(self) -> None:
        path = self.dir / "report.xml"
        path.write_text(CTEST_MIXED, encoding="utf-8")
        env = dict(os.environ, GITHUB_ACTIONS="true", GITHUB_STEP_SUMMARY=str(self.summary))
        result = subprocess.run(
            [sys.executable, "-I", str(GATE), str(path), "--title", "CTest: a, b"],
            capture_output=True,
            text=True,
            env=env,
            check=False,
        )
        self.assertEqual(result.returncode, 1)
        self.assertIn("::error title=CTest%3A a%2C b::failing: failed (Failed)", result.stdout)

    def test_help_exits_zero(self) -> None:
        result = subprocess.run(
            [sys.executable, "-I", str(GATE), "--help"], capture_output=True, text=True, check=False
        )
        self.assertEqual(result.returncode, 0)
        self.assertIn("usage:", result.stdout)

    def test_usage_error_exits_two(self) -> None:
        result = subprocess.run(
            [sys.executable, "-I", str(GATE)], capture_output=True, text=True, check=False
        )
        self.assertEqual(result.returncode, 2)


class RealCTestTest(unittest.TestCase):
    """The gate against the report of the CTest on PATH, not a fixture."""

    def setUp(self) -> None:
        if shutil.which("cmake") is None or shutil.which("ctest") is None:
            if os.environ.get("REQUIRE_CMAKE") == "1":
                self.fail("REQUIRE_CMAKE=1 but cmake or ctest is not on PATH")
            self.skipTest("cmake and ctest are not on PATH")
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir)

    def run_ctest(self, cmake_lists: str) -> Path:
        source, build = self.dir / "src", self.dir / "build"
        source.mkdir()
        (source / "CMakeLists.txt").write_text(cmake_lists, encoding="utf-8")
        subprocess.run(
            ["cmake", "-S", str(source), "-B", str(build)], check=True, capture_output=True
        )
        report = self.dir / "junit.xml"
        subprocess.run(
            ["ctest", "--test-dir", str(build), "--output-junit", str(report)],
            capture_output=True,
            check=False,
        )
        return report

    def gate(self, report: Path) -> subprocess.CompletedProcess[str]:
        env = {
            k: v
            for k, v in os.environ.items()
            if k not in ("GITHUB_ACTIONS", "GITHUB_STEP_SUMMARY")
        }
        return subprocess.run(
            [sys.executable, "-I", str(GATE), str(report), "--require", "ok"],
            capture_output=True,
            text=True,
            env=env,
            check=False,
        )

    def test_real_skips_and_disabled_tests_fail_and_passes_pass(self) -> None:
        header = "cmake_minimum_required(VERSION 3.21)\nproject(probe NONE)\nenable_testing()\n"
        passing = header + "add_test(NAME ok COMMAND ${CMAKE_COMMAND} -E true)\n"
        self.assertEqual(self.gate(self.run_ctest(passing)).returncode, 0)

        shutil.rmtree(self.dir / "src")
        shutil.rmtree(self.dir / "build")
        mixed = passing + textwrap.dedent(
            """\
            add_test(NAME skipped COMMAND ${CMAKE_COMMAND} -E false)
            set_tests_properties(skipped PROPERTIES SKIP_RETURN_CODE 1)
            add_test(NAME disabled COMMAND ${CMAKE_COMMAND} -E true)
            set_tests_properties(disabled PROPERTIES DISABLED TRUE)
            """
        )
        result = self.gate(self.run_ctest(mixed))
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("PROBLEM: skipped: not run", result.stdout)
        self.assertIn("PROBLEM: disabled: not run", result.stdout)


if __name__ == "__main__":
    unittest.main()

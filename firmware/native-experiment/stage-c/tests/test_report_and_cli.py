import io
import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SUITE = os.path.join(HERE, "..")
sys.path.insert(0, SUITE)

import fixture  # noqa: E402
import results  # noqa: E402
from twin import screen_rows, words_for  # noqa: E402


def doc_with(*cases):
    return results.document("t", ("abc", False), None, {}, "2026-12-20T00:00:00Z", 1.0, list(cases))


class Results(unittest.TestCase):
    def test_a_failed_check_fails_the_case_and_names_itself(self):
        c = results.Case("a")
        c.check(True, "fine")
        c.check(False, "frame differs")
        c.finish()
        self.assertEqual((c.result, c.detail), ("fail", "frame differs"))

    def test_shape_and_exit_codes(self):
        ok = results.Case("ok").finish()
        doc = doc_with(ok)
        self.assertEqual((doc["version"], doc["level"], doc["revision"]["tandem"]), (1, "NATIVE", "abc"))
        self.assertEqual(results.exit_code(doc), 0)
        for bad in ("fail", "error", "xpass"):
            self.assertEqual(results.exit_code(doc_with(results.Case("x").finish(bad))), 1, bad)
        for fine in ("skip", "info", "xfail"):
            self.assertEqual(results.exit_code(doc_with(results.Case("x").finish(fine))), 0, fine)

    def test_validation_refuses_malformed_documents(self):
        c = results.Case("a").finish()
        with self.assertRaises(ValueError):
            doc_with(c, results.Case("a").finish())  # the same id twice
        with self.assertRaises(ValueError):
            results.Case("a").finish("maybe")
        bad = results.Case("b")
        bad.artifacts.append("/abs/path.png")
        with self.assertRaises(ValueError):
            doc_with(bad.finish())
        with self.assertRaises(TypeError):
            results.Case("c").metric("x", True)
        with self.assertRaises(ValueError):
            results.Case("d").as_json()  # never finished

    def test_observations_are_strings_or_numbers(self):
        c = results.Case("a")
        c.observe("list", ["x", 1])
        c.observe("flag", True)
        c.finish()
        self.assertEqual(c.observations, {"list": '["x", 1]', "flag": "true"})

    def test_markdown_says_whether_the_build_records_were_checked(self):
        doc = doc_with(results.Case("a").finish("pass"))
        doc["toolchain"]["build_record"] = "matched"
        self.assertIn("Build records: matched", results.markdown(doc))
        doc["toolchain"]["build_record"] = "not checked"
        md = results.markdown(doc)
        self.assertIn("Build records: NOT CHECKED (--no-build-record)", md)
        self.assertIn("may be stale", md)
        del doc["toolchain"]["build_record"]
        self.assertNotIn("Build records", results.markdown(doc))

    def test_markdown_says_whether_the_named_checkout_holds_the_binarys_sources(self):
        doc = doc_with(results.Case("a").finish("pass"))
        doc["revision"].update(native_sources="match", native_sources_differ=[])
        self.assertIn("Revision: the named checkout holds every source", results.markdown(doc))
        doc["revision"].update(native_sources="differ", native_sources_differ=[f"f{i}.cpp" for i in range(7)])
        md = results.markdown(doc)
        self.assertIn("Revision: NOT the native binary's: 7 of the sources it was built from differ", md)
        self.assertIn("(f0.cpp, f1.cpp, f2.cpp, f3.cpp, f4.cpp, ...)", md)
        for status in ("not checked", None):
            with self.subTest(status=status):
                doc["revision"]["native_sources"] = status
                self.assertNotIn("Revision:", results.markdown(doc))

    def test_markdown_names_failures(self):
        c = results.Case("stagec.c1").finish("fail", "frame differs | here")
        md = results.markdown(doc_with(c), "attention")
        self.assertIn("FAILED", md)
        self.assertIn("frame differs \\| here", md)
        self.assertIn("## Owner attention [I]", md)


class Files(unittest.TestCase):
    def test_toolchain_records_each_binarys_sha256(self):
        import hashlib  # noqa: PLC0415
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "tool")
            with open(path, "wb") as f:
                f.write(b"binary bytes")
            t = results.toolchain(path, None, os.path.join(d, "missing"))
            self.assertEqual(t["native"], {"name": "tool", "bytes": 12,
                                           "sha256": hashlib.sha256(b"binary bytes").hexdigest()})
            self.assertIsNone(t["headless"])
            self.assertIsNone(t["oracle"])

    def test_write_leaves_both_files_whole_and_nothing_else(self):
        with tempfile.TemporaryDirectory() as d:
            doc = doc_with(results.Case("a").finish("pass"))
            results.write(d, doc)
            self.assertEqual(sorted(os.listdir(d)), ["results.json", "summary.md"])
            with open(os.path.join(d, "results.json"), encoding="utf-8") as f:
                self.assertEqual(json.load(f), doc)

    def test_a_failed_write_leaves_no_results_and_keeps_an_earlier_file(self):
        with tempfile.TemporaryDirectory() as d:
            doc = doc_with(results.Case("a").finish("pass"))
            real = results.markdown
            results.markdown = lambda *a, **k: (_ for _ in ()).throw(OSError("disk full"))
            try:
                with self.assertRaises(OSError):
                    results.write(d, doc)
            finally:
                results.markdown = real
            self.assertEqual(os.listdir(d), [], "results.json is written last, after its summary")
            results.write(d, doc)
            with open(os.path.join(d, "summary.md"), encoding="utf-8") as f:
                summary = f.read()
            bad = dict(doc, cases=[dict(doc["cases"][0], metrics={"x": object()})])
            with self.assertRaises(TypeError):
                results.write(d, bad)
            with open(os.path.join(d, "results.json"), encoding="utf-8") as f:
                self.assertEqual(json.load(f), doc)
            with open(os.path.join(d, "summary.md"), encoding="utf-8") as f:
                self.assertEqual(f.read(), summary)
            self.assertEqual(sorted(os.listdir(d)), ["results.json", "summary.md"])


class Twin(unittest.TestCase):
    def test_commands_to_key_script_words(self):
        self.assertEqual(words_for("text 12"), ["type:12"])
        self.assertEqual(words_for("text 1 2 3"), ['"type:1 2 3"'])
        self.assertEqual(words_for("key enter esc"), ["enter", "esc"])
        self.assertEqual(words_for("ekey enter esc"), words_for("key enter esc"))
        self.assertEqual(words_for("etext 1 2 3"), words_for("text 1 2 3"))
        self.assertEqual(words_for("sync 20000"), ["wait:60000"])
        self.assertEqual(words_for("state"), [])
        self.assertEqual(words_for("dump"), [])

    def test_screen_rows(self):
        self.assertEqual(screen_rows("a\n\nb\n"), ["a", "", "b"])


class Fixture(unittest.TestCase):
    def test_sizes_and_determinism(self):
        a, b = fixture.files(), fixture.files()
        self.assertEqual(a, b)
        for role, target in fixture.TARGETS.items():
            self.assertEqual(len(a[f"{role}.toml"].encode()), target)

    def test_neutral_words_only(self):
        allowed = set(fixture.WORDS)
        for name, text in fixture.files().items():
            if name == "adventure.toml":
                continue
            for line in text.splitlines():
                if line.startswith(("#", "[", "title", "text", "label", "goto", "set", "ending", '"""')) or not line:
                    continue
                # The last scene's padding may cut a word to land on the exact size.
                for token in line.replace(".", " ").split():
                    self.assertTrue(token in allowed or any(w.startswith(token) for w in allowed), line)


class Cli(unittest.TestCase):
    def run_cli(self, *args):
        return subprocess.run([sys.executable, "-B", os.path.join(SUITE, "stagec.py"), *args],
                              capture_output=True, text=True, timeout=60)

    def test_help_on_stdout(self):
        r = self.run_cli("-h")
        self.assertEqual(r.returncode, 0)
        self.assertIn("Native stage C", r.stdout)

    def test_usage_error(self):
        self.assertEqual(self.run_cli("run").returncode, 2)

    def test_missing_binary(self):
        with tempfile.TemporaryDirectory() as d:
            r = self.run_cli("run", "--native", os.path.join(d, "nope"), "--headless", os.path.join(d, "nope"),
                             "--oracle", os.path.join(d, "nope"), "--content", d, "--out", os.path.join(d, "out"))
        self.assertEqual(r.returncode, 3)

    def test_the_oracle_is_required(self):
        # Valid otherwise (content with example/, a new out folder): only the oracle is missing.
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "content", "example"))
            r = self.run_cli("run", "--native", sys.executable, "--headless", sys.executable,
                             "--content", os.path.join(d, "content"), "--out", os.path.join(d, "out"))
            self.assertEqual(r.returncode, 2)
            self.assertIn("--oracle", r.stderr)
            self.assertFalse(os.path.exists(os.path.join(d, "out")))

    def test_non_empty_out_refused(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "content", "example"))
            os.makedirs(os.path.join(d, "out"))
            open(os.path.join(d, "out", "x"), "w").close()
            r = self.run_cli("run", "--native", sys.executable, "--headless", sys.executable, "--oracle", sys.executable,
                             "--content", os.path.join(d, "content"), "--out", os.path.join(d, "out"))
        self.assertEqual(r.returncode, 2)

    def test_a_binary_without_its_build_record_is_refused_before_anything_runs(self):
        # Valid otherwise; sys.executable has no record (build_record.py). Nothing is written.
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "content", "example"))
            r = self.run_cli("run", "--native", sys.executable, "--headless", sys.executable, "--oracle", sys.executable,
                             "--content", os.path.join(d, "content"), "--out", os.path.join(d, "out"))
            self.assertEqual(r.returncode, 3)
            self.assertIn("no build record", r.stderr)
            self.assertFalse(os.path.exists(os.path.join(d, "out")))

    def test_a_cases_filter_that_matches_nothing_is_a_usage_error(self):
        # Valid otherwise: one pattern that matches a case, one that matches none. Nothing runs.
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "content", "example"))
            for patterns in (["no.such.case*"], ["stagec.c1.*", "no.such.case*"]):
                args = ["run", "--native", sys.executable, "--headless", sys.executable, "--oracle", sys.executable,
                        "--content", os.path.join(d, "content"), "--out", os.path.join(d, "out")]
                for p in patterns:
                    args += ["--cases", p]
                r = self.run_cli(*args)
                self.assertEqual(r.returncode, 2, patterns)
                self.assertIn("no.such.case*", r.stderr)
                self.assertNotIn("stagec.c1.*", r.stderr.split("match no case")[0])
                self.assertFalse(os.path.exists(os.path.join(d, "out")))

    def test_fixture_command(self):
        with tempfile.TemporaryDirectory() as d:
            r = self.run_cli("fixture", "--out", os.path.join(d, "capacity"))
            self.assertEqual(r.returncode, 0)
            report = json.load(io.StringIO(r.stdout))
            self.assertEqual(report["version"], 1)
            self.assertEqual(report["files"]["r1.toml"], 23350)
            self.assertEqual(self.run_cli("fixture", "--out", os.path.join(d, "capacity")).returncode, 2)


if __name__ == "__main__":
    unittest.main()

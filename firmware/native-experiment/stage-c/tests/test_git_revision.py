"""The revision a run records when Git can't answer: unknown (null), never a crash that
loses the whole run's results."""

import contextlib
import io
import os
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))

import results  # noqa: E402


class GitRevisionTest(unittest.TestCase):
    def quietly(self, root):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rev = results.git_revision(root)
        return rev, err.getvalue()

    def test_no_git_on_the_path_is_an_unknown_revision(self):
        with tempfile.TemporaryDirectory() as empty, mock.patch.dict(os.environ, {"PATH": empty}):
            rev, err = self.quietly(HERE)
        self.assertEqual(rev, (None, None))
        self.assertIn("revision unknown", err)

    def test_a_git_that_hangs_is_an_unknown_revision(self):
        hung = subprocess.TimeoutExpired(["git"], 30)
        with mock.patch.object(results.subprocess, "run", side_effect=hung):
            rev, err = self.quietly(HERE)
        self.assertEqual(rev, (None, None))
        self.assertIn("TimeoutExpired", err)

    def test_a_folder_outside_any_repository_is_unknown_too(self):
        with tempfile.TemporaryDirectory() as d:
            rev, _ = self.quietly(d)
        self.assertEqual(rev[0], None)


if __name__ == "__main__":
    unittest.main()

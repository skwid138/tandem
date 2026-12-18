#!/usr/bin/env python3
"""Tests for stack_bound.py, against a fake objdump that prints a written disassembly.

    python3 -I firmware/cardputer/scripts/test_stack_bound.py

The real bound needs a built image and the Xtensa toolchain; these tests
pin the method on small disassemblies, and that a function objdump showed
only as data words never quietly counts as a bound of 0.
"""

import contextlib
import io
import os
import stat
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stack_bound  # noqa: E402

# KNOWN_CALLS must find its callees in every image, so each disassembly
# carries them, unreached from the roots the tests name.
KNOWN = """
42000100 <tandem::Game::Impl::start()>:
42000100:\t004136        \tentry\ta1, 32
42000103:\tf01d          \tretw.n

42000110 <tandem::Game::handleKey(tandem::KeyEvent const&)>:
42000110:\t004136        \tentry\ta1, 32
42000113:\tf01d          \tretw.n

42000120 <(anonymous namespace)::startGame()>:
42000120:\t004136        \tentry\ta1, 32
42000123:\tf01d          \tretw.n
"""

ROOT_CALLS_LEAF = """
Disassembly of section .flash.text:

42000000 <root>:
42000000:\t004136        \tentry\ta1, 32
42000003:\t0001e5        \tcall8\t42000010 <leaf>
42000006:\tf01d          \tretw.n

42000010 <leaf>:
42000010:\t006136        \tentry\ta1, 48
42000013:\tf01d          \tretw.n
""" + KNOWN

# The root as objdump printed loopTask in a diagnostics build: words only.
ROOT_AS_DATA = """
Disassembly of section .flash.text:

42000000 <root>:
42000000:\ta5004136 \t
42000004:\t4e253c11 \t
""" + KNOWN

LEAF_AS_DATA = """
Disassembly of section .flash.text:

42000000 <root>:
42000000:\t004136        \tentry\ta1, 32
42000003:\t0001e5        \tcall8\t42000010 <leaf>
42000006:\tf01d          \tretw.n

42000010 <leaf>:
42000010:\ta5004136 \t
""" + KNOWN

# Only the head shown as data, the entry among it: the rest decodes.
ROOT_HEAD_AS_DATA = """
Disassembly of section .flash.text:

42000000 <root>:
42000000:\ta5004136 \t
42000004:\t0001e5        \tcall8\t42000010 <leaf>
42000007:\tf01d          \tretw.n

42000010 <leaf>:
42000010:\t006136        \tentry\ta1, 48
42000013:\tf01d          \tretw.n
""" + KNOWN

LEAF_HEAD_AS_DATA = """
Disassembly of section .flash.text:

42000000 <root>:
42000000:\t004136        \tentry\ta1, 32
42000003:\t0001e5        \tcall8\t42000010 <leaf>
42000006:\tf01d          \tretw.n

42000010 <leaf>:
42000010:\ta5006136 \t
42000014:\tf01d          \tretw.n
""" + KNOWN


class StackBoundTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        tools = os.path.join(self.tmp.name, "bin")
        os.mkdir(tools)
        # objdump -d ELF prints the "ELF" (here, the disassembly itself);
        # c++filt returns the names as they are.
        for name, body in (("xtensa-esp32s3-elf-objdump", 'cat "$2"\n'), ("xtensa-esp32s3-elf-c++filt", "cat\n")):
            path = os.path.join(tools, name)
            with open(path, "w", encoding="utf-8") as f:
                f.write("#!/bin/sh\n" + body)
            os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)
        self.tools = tools

    def run_bound(self, disassembly, *roots):
        elf = os.path.join(self.tmp.name, "image.dis")
        with open(elf, "w", encoding="utf-8") as f:
            f.write(disassembly)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            try:
                status = stack_bound.main([elf, "--toolchain", self.tools, *roots])
            except SystemExit as e:
                return e.code, out.getvalue()
        return status, out.getvalue()

    def test_bound_is_the_frames_along_the_heaviest_path(self):
        status, out = self.run_bound(ROOT_CALLS_LEAF, "root")
        self.assertEqual(status, 0)
        self.assertIn("root: 80 bytes", out)
        self.assertNotIn("UNDECODED", out)

    def test_a_root_shown_only_as_data_is_an_error_not_a_bound_of_zero(self):
        status, out = self.run_bound(ROOT_AS_DATA, "root")
        self.assertIsInstance(status, str)
        self.assertIn("decoded no instruction of the root 'root'", status)
        self.assertIn(".xt.prop", status)
        self.assertNotIn("bytes", out)

    def test_a_callee_shown_only_as_data_is_listed(self):
        status, out = self.run_bound(LEAF_AS_DATA, "root")
        self.assertEqual(status, 0)
        self.assertIn("root: 32 bytes", out)
        self.assertIn("UNDECODED, counted as 0 B: leaf", out)

    def test_a_root_whose_entry_is_shown_as_data_is_an_error(self):
        status, out = self.run_bound(ROOT_HEAD_AS_DATA, "root")
        self.assertIsInstance(status, str)
        self.assertIn("decoded no entry of the root 'root'", status)
        self.assertNotIn("bytes", out)

    def test_a_callee_whose_entry_is_shown_as_data_is_listed(self):
        status, out = self.run_bound(LEAF_HEAD_AS_DATA, "root")
        self.assertEqual(status, 0)
        self.assertIn("root: 32 bytes", out)
        self.assertIn("NO ENTRY decoded, counted as 0 B: leaf", out)
        self.assertNotIn("UNDECODED", out)

    def test_a_root_that_names_no_function_is_an_error(self):
        status, out = self.run_bound(ROOT_CALLS_LEAF, "nothing")
        self.assertEqual(status, "stack_bound: the root 'nothing' names no function")
        self.assertEqual(out, "")


if __name__ == "__main__":
    unittest.main()

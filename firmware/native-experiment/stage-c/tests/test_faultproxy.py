import os
import sys
import threading
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

from faultproxy import LineFaults, Pump, Rule  # noqa: E402

LINE = b"[tandem] test 12 ok frame hash=0123456789abcdef w=240 h=135\n"
OTHER = b"[tandem] status v=1 ev=play boot=0000abcd\n"


def out(faults, line):
    return b"".join(data for _, data in faults.apply(line))


class Transform(unittest.TestCase):
    def test_no_rule_passes_through(self):
        self.assertEqual(LineFaults().apply(LINE), [(0.0, LINE)])

    def test_truncate_keeps_the_newline(self):
        f = LineFaults()
        f.arm(Rule("truncate", r" ok frame ", keep=20))
        self.assertEqual(out(f, LINE), LINE[:20] + b"\n")

    def test_only_matching_lines_and_only_n_times(self):
        f = LineFaults()
        rule = f.arm(Rule("drop", r" ok frame ", times=2))
        self.assertEqual(out(f, OTHER), OTHER)
        self.assertEqual(out(f, LINE), b"")
        self.assertEqual(out(f, LINE), b"")
        self.assertEqual(out(f, LINE), LINE)
        self.assertEqual(rule.fired, 2)
        self.assertEqual(f.pending(), [])

    def test_garbage_is_its_own_line_without_newlines_inside(self):
        f = LineFaults(seed=3)
        f.arm(Rule("garbage", None, count=50))
        data = out(f, LINE)
        self.assertTrue(data.endswith(b"\n" + LINE))
        junk = data[: -len(LINE) - 1]
        self.assertEqual(len(junk), 50)
        self.assertNotIn(b"\n", junk)
        self.assertNotIn(b"\r", junk)

    def test_corrupt_changes_count_bytes_after_the_prefix_only(self):
        f = LineFaults(seed=5)
        f.arm(Rule("corrupt", None, count=3))
        data = out(f, LINE)
        self.assertEqual(len(data), len(LINE))
        diffs = [i for i in range(len(LINE)) if data[i] != LINE[i]]
        self.assertEqual(len(diffs), 3)
        self.assertGreaterEqual(min(diffs), len(b"[tandem] test 12 "))

    def test_corrupt_within_a_value_keeps_its_alphabet(self):
        f = LineFaults(seed=9)
        f.arm(Rule("corrupt", None, count=1, alphabet="0123456789abcdef", start_after="hash="))
        data = out(f, LINE)
        start = LINE.index(b"hash=") + 5
        self.assertEqual(data[:start], LINE[:start])
        self.assertEqual(data[start + 16:], LINE[start + 16:])
        self.assertNotEqual(data[start:start + 16], LINE[start:start + 16])
        self.assertTrue(all(c in b"0123456789abcdef" for c in data[start:start + 16]))

    def test_partial_and_duplicate(self):
        f = LineFaults()
        f.arm(Rule("partial", None, text="[tandem] test 12 ok fr"))
        self.assertEqual(out(f, LINE), b"[tandem] test 12 ok fr" + LINE)
        f.arm(Rule("duplicate", None))
        self.assertEqual(out(f, LINE), LINE + LINE)

    def test_delay_is_reported_not_slept(self):
        f = LineFaults()
        f.arm(Rule("delay", None, seconds=2.5))
        t0 = time.monotonic()
        self.assertEqual(f.apply(LINE), [(2.5, LINE)])
        self.assertLess(time.monotonic() - t0, 0.5)

    def test_same_seed_same_faults(self):
        a, b = LineFaults(seed=11), LineFaults(seed=11)
        for f in (a, b):
            f.arm(Rule("corrupt", None, count=4))
        self.assertEqual(out(a, LINE), out(b, LINE))

    def test_unknown_kind(self):
        with self.assertRaises(ValueError):
            Rule("scramble")


class PumpEndToEnd(unittest.TestCase):
    def test_order_kept_through_a_delay_and_eof_closes(self):
        src_r, src_w = os.pipe()
        dst_r, dst_w = os.pipe()
        f = LineFaults()
        f.arm(Rule("delay", r"second", seconds=0.3))
        Pump(src_r, dst_w, f).start()
        os.write(src_w, b"first\nsecond\nthird\nunterminated")
        os.close(src_w)
        got = b""
        t0 = time.monotonic()
        while True:
            chunk = os.read(dst_r, 4096)
            if not chunk:
                break
            got += chunk
        self.assertEqual(got, b"first\nsecond\nthird\nunterminated")
        self.assertGreaterEqual(time.monotonic() - t0, 0.25)
        os.close(dst_r)

    def test_stop_ends_a_long_delay(self):
        src_r, src_w = os.pipe()
        dst_r, dst_w = os.pipe()
        f = LineFaults()
        f.arm(Rule("delay", None, seconds=30))
        p = Pump(src_r, dst_w, f).start()
        os.write(src_w, b"line\n")
        time.sleep(0.1)
        p.stop()
        os.close(src_w)
        done = threading.Event()

        def drain():
            while os.read(dst_r, 4096):
                pass
            done.set()
        threading.Thread(target=drain, daemon=True).start()
        self.assertTrue(done.wait(5), "the pump didn't end after stop()")


if __name__ == "__main__":
    unittest.main()

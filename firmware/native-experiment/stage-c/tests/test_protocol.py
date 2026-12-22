import base64
import os
import struct
import sys
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # the tests' own helpers, under -I too

from fakedevice import FakeDevice, hello_line  # noqa: E402
from protocol import (Client, ErrorReply, LinkClosed, MalformedReply, Reply, Timeout,  # noqa: E402
                      decode_dump, fnv1a64, last_segment, parse_protocol_line, rle16_decode, text_hash,
                      unescape, validate_terminal)

STATE_OK = "ok state screen=scene role=r1 scene=s000 flags=0 items=0"


def rle16_literal(pixels):
    """Pixels as rle16 literal runs of at most 128."""
    out = bytearray()
    for i in range(0, len(pixels), 128):
        run = pixels[i:i + 128]
        out.append(len(run) - 1)
        out += struct.pack(f"<{len(run)}H", *run)
    return bytes(out)


def dump_reply(pixels, w, h, chunk=144):
    data = rle16_literal(pixels)
    chunks = [base64.b64encode(data[i:i + chunk]).decode() for i in range(0, len(data), chunk)]
    tail = (f"fmt=rgb565le enc=rle16 w={w} h={h} bytes={len(data)} chunks={len(chunks)} "
            f"hash={fnv1a64(pixels)} panel=engine")
    return Reply("7", "ok", "dump", tail, [("dump", f"{i} {c}") for i, c in enumerate(chunks)])


class Pure(unittest.TestCase):
    def test_fnv_of_nothing_is_the_offset_basis(self):
        self.assertEqual(fnv1a64([]), "cbf29ce484222325")

    def test_rle16_repeat_and_literal(self):
        data = bytes([0x81]) + struct.pack("<H", 0xABCD) + bytes([0x01]) + struct.pack("<HH", 1, 2)
        self.assertEqual(rle16_decode(data), [0xABCD, 0xABCD, 0xABCD, 1, 2])

    def test_rle16_run_past_the_end(self):
        with self.assertRaises(ValueError):
            rle16_decode(bytes([0x05, 0x00, 0x00]))

    def test_last_segment_keeps_what_follows_the_last_marker(self):
        merged = "[tandem] test 5 ok st[tandem] test 5 " + STATE_OK
        self.assertEqual(last_segment(merged), "[tandem] test 5 " + STATE_OK)
        self.assertEqual(last_segment("noise"), "noise")

    def test_unescaped_bytes_make_a_protocol_line_malformed(self):
        with self.assertRaises(MalformedReply):
            parse_protocol_line("[tandem] test 5 ok frame\x01 hash=0")

    def test_empty_payload_data_line(self):
        self.assertEqual(parse_protocol_line("[tandem] test 5 adventure "), ("5", "adventure", ""))

    def test_missing_field_is_malformed_not_defaulted(self):
        r = Reply("5", "ok", "frame", "hash=0123456789abcdef w=240 h=135 pending=0 presents=3 panel=engine disp_w=240", [])
        with self.assertRaises(MalformedReply):
            validate_terminal(r, "frame")

    def test_wrong_verb_is_malformed(self):
        with self.assertRaises(MalformedReply):
            validate_terminal(Reply("5", "ok", "fr", "", []), "frame")

    def test_unescape(self):
        self.assertEqual(unescape(r"a\x5bb\\c\x20d"), "a[b\\c d")

    def test_text_hash_is_fnv1a_of_the_rows_joined_by_newlines(self):
        h = 0xCBF29CE484222325
        for b in b"a\nb":
            h = ((h ^ b) * 0x100000001B3) & ((1 << 64) - 1)
        self.assertEqual(text_hash(["a", "b"]), f"{h:016x}")
        self.assertNotEqual(text_hash(["a", "b"]), text_hash(["ab"]))


class Dumps(unittest.TestCase):
    def setUp(self):
        self.pixels = [(i * 31) & 0xFFFF for i in range(20 * 15)]

    def test_a_good_dump_decodes(self):
        self.assertEqual(decode_dump(dump_reply(self.pixels, 20, 15)), (20, 15, self.pixels))

    def test_a_chunk_twice(self):
        r = dump_reply(self.pixels, 20, 15)
        r.data.insert(2, r.data[1])
        with self.assertRaises(MalformedReply):
            decode_dump(r)

    def test_a_missing_chunk(self):
        r = dump_reply(self.pixels, 20, 15)
        del r.data[1]
        with self.assertRaises(MalformedReply):
            decode_dump(r)

    def test_a_corrupted_chunk_fails_the_hash(self):
        r = dump_reply(self.pixels, 20, 15)
        seq, b64 = r.data[1][1].split(" ")
        raw = bytearray(base64.b64decode(b64))
        raw[10] ^= 0x40  # a pixel's byte, not a run header
        r.data[1] = ("dump", f"{seq} {base64.b64encode(bytes(raw)).decode()}")
        with self.assertRaises(MalformedReply):
            decode_dump(r)

    def test_not_base64(self):
        r = dump_reply(self.pixels, 20, 15)
        r.data[0] = ("dump", "0 !!!!")
        with self.assertRaises(MalformedReply):
            decode_dump(r)

    def test_wrong_size(self):
        r = dump_reply(self.pixels, 20, 15)
        r.fields["w"] = "21"
        with self.assertRaises(MalformedReply):
            decode_dump(r)


class ClientOverAPipe(unittest.TestCase):
    def make(self, handler):
        self.dev = FakeDevice(handler)
        self.addCleanup(self.dev.close)
        return Client(self.dev.d2h_r, self.dev.h2d_w)

    def test_reply_found_among_noise_and_other_ids(self):
        def handler(rid, verb, args):
            if verb == "hello":
                return hello_line(rid)
            return (b"\x00\xffgarbage\n[tandem] status v=1 ev=ask boot=0000abcd reset=poweron\n"
                    + f"[tandem] test 1 {STATE_OK}\n[tandem] test {rid} adventure capacity\n"
                      f"[tandem] test {rid} {STATE_OK}\n".encode())
        c = self.make(handler)
        c.resync(timeout=2)
        st = c.state(timeout=2)
        self.assertEqual((st["role"], st["scene"], st["adventure"]), ("r1", "s000", "capacity"))
        self.assertEqual(c.stray, 1)
        self.assertEqual(c.unexpected_boots, [])

    def test_a_silent_device_times_out_within_the_bound(self):
        c = self.make(lambda rid, verb, args: None)
        t0 = time.monotonic()
        with self.assertRaises(Timeout):
            c.cmd("state", timeout=0.3)
        self.assertLess(time.monotonic() - t0, 1.0)

    def test_hang_up_is_link_closed(self):
        c = self.make(lambda rid, verb, args: None)
        self.dev.hang_up()
        with self.assertRaises(LinkClosed):
            c.cmd("state", timeout=2)

    def test_err_raises(self):
        c = self.make(lambda rid, verb, args: f"[tandem] test {rid} err state no-game detail=library\n".encode())
        with self.assertRaises(ErrorReply):
            c.state(timeout=2)

    def test_resync_discards_everything_before_its_hello(self):
        def handler(rid, verb, args):
            if verb == "hello":
                return (f"[tandem] test {int(rid) - 1} ok frame hash=0123456789abcdef\n".encode() + hello_line(rid))
            return None
        c = self.make(handler)
        self.assertEqual(c.resync(timeout=2)["boot"], "0000abcd")

    def test_a_new_boot_without_reset_is_unexpected(self):
        boots = iter(["0000abcd", "1111abcd"])

        def handler(rid, verb, args):
            return hello_line(rid, boot=next(boots)) if verb == "hello" else None
        c = self.make(handler)
        c.resync(timeout=2)
        c.resync(timeout=2)
        self.assertEqual(c.unexpected_boots, ["1111abcd"])

    def test_a_new_boot_after_reset_is_expected(self):
        def handler(rid, verb, args):
            if verb == "reset":
                return (f"[tandem] test {rid} ok reset delay_ms=300\n"
                        "[tandem] status v=1 ev=boot boot=2222abcd reset=sw\n").encode()
            return hello_line(rid)
        c = self.make(handler)
        c.resync(timeout=2)
        c.cmd("reset", timeout=2)
        c.wait_for(r"ev=boot", timeout=2)
        self.assertEqual(c.boot, "2222abcd")
        self.assertEqual(c.unexpected_boots, [])

    def test_a_stray_partial_line_does_not_answer_the_command(self):
        def handler(rid, verb, args):
            return f"[tandem] test {rid} ok st[tandem] test {rid} {STATE_OK}\n".encode()
        c = self.make(handler)
        self.assertEqual(c.state(timeout=2)["scene"], "s000")
        self.assertEqual(c.cut_segments, 1)

    def test_a_truncated_terminal_is_malformed(self):
        c = self.make(lambda rid, verb, args: f"[tandem] test {rid} ok fra\n".encode())
        with self.assertRaises(MalformedReply):
            c.frame(timeout=2)


if __name__ == "__main__":
    unittest.main()

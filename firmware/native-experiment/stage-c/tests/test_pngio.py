import os
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import pngio  # noqa: E402


def png_with_filter(width, height, rgb_rows, f):
    """An 8-bit RGB PNG whose every row uses filter f (1-4), built independently of pngio."""
    bpp, stride = 3, width * 3
    prev = bytearray(stride)
    raw = bytearray()
    for row in rgb_rows:
        line = bytearray(b for px in row for b in px)
        out = bytearray(stride)
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1:
                pred = a
            elif f == 2:
                pred = b
            elif f == 3:
                pred = (a + b) >> 1
            else:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
            out[i] = (line[i] - pred) & 0xFF
        raw += bytes([f]) + out
        prev = line

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(raw))) + chunk(b"IEND", b""))


class RoundTrip(unittest.TestCase):
    def test_every_rgb565_value_survives_png_and_back(self):
        pixels = list(range(65536))
        data = pngio.encode_rgb565(256, 256, pixels)
        w, h, rows = pngio.decode(data)
        self.assertEqual((w, h), (256, 256))
        self.assertEqual([pngio.rgb_to_rgb565(*px) for row in rows for px in row], pixels)

    def test_file_round_trip(self):
        pixels = [(i * 7919) & 0xFFFF for i in range(240 * 135)]
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "f.png")
            pngio.write_rgb565(path, 240, 135, pixels)
            self.assertEqual(pngio.read_rgb565(path), (240, 135, pixels))

    def test_every_png_filter_decodes(self):
        rows = [[((x * 37 + y * 11) & 0xFF, (x * y) & 0xFF, (255 - x * 3) & 0xFF) for x in range(17)] for y in range(9)]
        for f in (1, 2, 3, 4):
            with self.subTest(filter=f):
                self.assertEqual(pngio.decode(png_with_filter(17, 9, rows, f)), (17, 9, rows))


class Failures(unittest.TestCase):
    def setUp(self):
        self.good = pngio.encode_rgb565(4, 2, [0, 1, 2, 3, 4, 5, 6, 7])

    def test_not_a_png(self):
        with self.assertRaises(ValueError):
            pngio.decode(b"GIF89a" + self.good[6:])

    def test_bad_crc(self):
        bad = bytearray(self.good)
        bad[30] ^= 0xFF  # inside IHDR's or IDAT's bytes
        with self.assertRaises(ValueError):
            pngio.decode(bytes(bad))

    def test_truncated(self):
        with self.assertRaises(ValueError):
            pngio.decode(self.good[:-20])

    def test_wrong_pixel_count(self):
        with self.assertRaises(ValueError):
            pngio.encode_rgb565(4, 2, [0] * 7)

    def test_sixteen_bit_png_refused(self):
        ihdr = struct.pack(">IIBBBBB", 1, 1, 16, 2, 0, 0, 0)
        body = b"\x89PNG\r\n\x1a\n" + struct.pack(">I", 13) + b"IHDR" + ihdr + struct.pack(">I", zlib.crc32(b"IHDR" + ihdr))
        with self.assertRaises(ValueError):
            pngio.decode(body)


class Diff(unittest.TestCase):
    def test_counts_and_box(self):
        a = [0] * 20
        b = list(a)
        b[6] = 0xFFFF   # (1, 1) in a 5 x 4 frame
        b[13] = 0x1234  # (3, 2)
        count, bbox, rows = pngio.diff(5, 4, a, b)
        self.assertEqual((count, bbox), (2, (1, 1, 3, 2)))
        self.assertEqual(rows[1][1], (255, 0, 255))
        self.assertNotEqual(rows[0][0], (255, 0, 255))

    def test_identical(self):
        self.assertEqual(pngio.diff(2, 2, [1, 2, 3, 4], [1, 2, 3, 4])[:2], (0, None))

    def test_size_mismatch(self):
        with self.assertRaises(ValueError):
            pngio.diff(2, 2, [1, 2, 3, 4], [1, 2, 3])


if __name__ == "__main__":
    unittest.main()

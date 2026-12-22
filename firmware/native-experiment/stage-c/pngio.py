"""RGB565 frames to PNG and back, and a difference image. Standard library only (zlib).

Encoding widens each channel the way platform/host/png_writer.cpp does (high bits repeated
into the low ones), so decoding back to RGB565 by keeping the high bits is exact, and a
native dump's PNG and tandem-headless's PNG of the same frame are byte-for-byte comparable
as pixels.
"""

import struct
import zlib

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def rgb565_to_rgb(p):
    r, g, b = (p >> 11) & 0x1F, (p >> 5) & 0x3F, p & 0x1F
    return (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)


def rgb_to_rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def _chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)


def encode_rgb(width, height, rgb_rows):
    """rgb_rows: height rows of width (r, g, b) tuples. Returns PNG bytes (8-bit RGB)."""
    raw = bytearray()
    for row in rgb_rows:
        if len(row) != width:
            raise ValueError("row width")
        raw.append(0)
        for r, g, b in row:
            raw += bytes((r, g, b))
    if len(rgb_rows) != height:
        raise ValueError("height")
    return (PNG_SIGNATURE + _chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + _chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + _chunk(b"IEND", b""))


def encode_rgb565(width, height, pixels):
    if len(pixels) != width * height:
        raise ValueError(f"{len(pixels)} pixels for {width} x {height}")
    rows = [[rgb565_to_rgb(p) for p in pixels[y * width:(y + 1) * width]] for y in range(height)]
    return encode_rgb(width, height, rows)


def write_rgb565(path, width, height, pixels):
    with open(path, "wb") as f:
        f.write(encode_rgb565(width, height, pixels))


def _paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def decode(data):
    """An 8-bit RGB or RGBA, non-interlaced PNG to (width, height, rows of (r, g, b))."""
    if data[:8] != PNG_SIGNATURE:
        raise ValueError("not a PNG")
    pos, idat, ihdr = 8, b"", None
    while pos < len(data):
        if pos + 8 > len(data):
            raise ValueError("truncated chunk header")
        (n,) = struct.unpack_from(">I", data, pos)
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + n]
        if len(body) != n or pos + 12 + n > len(data):
            raise ValueError(f"truncated {kind!r} chunk")
        (crc,) = struct.unpack_from(">I", data, pos + 8 + n)
        if crc != zlib.crc32(kind + body) & 0xFFFFFFFF:
            raise ValueError(f"bad CRC in {kind!r}")
        if kind == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
        pos += 12 + n
    if ihdr is None:
        raise ValueError("no IHDR")
    width, height, depth, colour, _, _, interlace = ihdr
    if depth != 8 or colour not in (2, 6) or interlace != 0:
        raise ValueError(f"unsupported PNG: depth {depth}, colour type {colour}, interlace {interlace}")
    bpp = 3 if colour == 2 else 4
    stride = width * bpp
    raw = zlib.decompress(idat)
    if len(raw) != height * (stride + 1):
        raise ValueError("image data has the wrong length")
    prev = bytearray(stride)
    rows = []
    for y in range(height):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 0xFF
            elif f == 2:
                line[i] = (line[i] + b) & 0xFF
            elif f == 3:
                line[i] = (line[i] + ((a + b) >> 1)) & 0xFF
            elif f == 4:
                line[i] = (line[i] + _paeth(a, b, c)) & 0xFF
            elif f != 0:
                raise ValueError(f"row {y}: unknown filter {f}")
        rows.append([tuple(line[x * bpp:x * bpp + 3]) for x in range(width)])
        prev = line
    return width, height, rows


def read_rgb565(path):
    with open(path, "rb") as f:
        width, height, rows = decode(f.read())
    return width, height, [rgb_to_rgb565(*px) for row in rows for px in row]


def diff(width, height, a, b):
    """(count, bbox, rows): pixels that differ between two RGB565 frames of the same size;
    the image shows a's pixels dimmed to grey, and every differing pixel in magenta."""
    if len(a) != width * height or len(b) != width * height:
        raise ValueError("frames of different sizes")
    count, x0, y0, x1, y1 = 0, width, height, -1, -1
    rows = []
    for y in range(height):
        row = []
        for x in range(width):
            pa, pb = a[y * width + x], b[y * width + x]
            if pa != pb:
                count += 1
                x0, y0, x1, y1 = min(x0, x), min(y0, y), max(x1, x), max(y1, y)
                row.append((255, 0, 255))
            else:
                r, g, bl = rgb565_to_rgb(pa)
                grey = (r * 30 + g * 59 + bl * 11) // 100 // 3
                row.append((grey, grey, grey))
        rows.append(row)
    bbox = None if count == 0 else (x0, y0, x1, y1)
    return count, bbox, rows


def side_by_side(width, height, frames, gap=4):
    """One RGB image: the frames (lists of RGB rows) left to right with a gap between."""
    total = width * len(frames) + gap * (len(frames) - 1)
    out = []
    for y in range(height):
        row = []
        for i, f in enumerate(frames):
            if i:
                row.extend([(40, 40, 40)] * gap)
            row.extend(f[y])
        out.append(row)
    return total, height, out


def rgb565_rows(width, height, pixels):
    return [[rgb565_to_rgb(p) for p in pixels[y * width:(y + 1) * width]] for y in range(height)]

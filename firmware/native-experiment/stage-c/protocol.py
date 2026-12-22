"""A strict, bounded client for the test build's serial protocol (version 2).

Spec: docs/research/test-build.md.

Rules this client adds to the spec, because they make faults visible instead of silent:
- Every wait has a deadline. Nothing here blocks without one.
- A received line is split at every "[tandem] " marker and only the last part is read:
  the device escapes "[" in every payload (\\x5b), so a protocol line holds no second
  marker, and an earlier part is the remains of a cut or stray line.
- A protocol line must be printable ASCII (the device escapes every other byte).
- Terminal lines are checked field by field for the verbs the suite uses; a missing or
  malformed field is a MalformedReply, never a default.
- A dump is accepted only when its chunks are numbered 0..n-1 once each, decode, have the
  reported byte and chunk counts, decode to w x h pixels, and those pixels hash to the
  reported hash.
- Every boot id seen (status lines, hello) is tracked; a new one the client did not cause
  with `reset` is recorded as an unexpected boot.
"""

import base64
import os
import re
import select
import struct
import time

MARK = "[tandem] "
TEST_PREFIX = "[tandem] test "
FNV_OFFSET = 0xCBF29CE484222325
FNV_PRIME = 0x100000001B3
MASK64 = (1 << 64) - 1

HEX8 = re.compile(r"^[0-9a-f]{8}$")
HEX16 = re.compile(r"^[0-9a-f]{16}$")
DIGITS = re.compile(r"^[0-9]+$")
STATUS_BOOT = re.compile(r"^\[tandem\] status .*\bboot=([0-9a-f]{8})\b")

# The terminal fields each verb must carry (spec, "Verbs"): name -> pattern.
_ANY = re.compile(r"^\S+$")
REQUIRED = {
    "hello": {"proto": re.compile(r"^2$"), "fw": _ANY, "boot": HEX8, "reset": _ANY, "mode": _ANY, "up_ms": DIGITS},
    "key": {"items": DIGITS, "steps": DIGITS, "ms": DIGITS},
    "text": {"items": DIGITS, "steps": DIGITS, "ms": DIGITS},
    "screen": {"source": _ANY, "rows": DIGITS, "hash": HEX16},
    "frame": {"hash": HEX16, "w": DIGITS, "h": DIGITS, "pending": re.compile(r"^[01]$"), "presents": DIGITS,
              "panel": _ANY, "disp_w": DIGITS, "disp_h": DIGITS},
    "dump": {"fmt": re.compile(r"^rgb565le$"), "enc": re.compile(r"^rle16$"), "w": DIGITS, "h": DIGITS,
             "bytes": DIGITS, "chunks": DIGITS, "hash": HEX16, "panel": _ANY},
    "sync": {"ms": DIGITS, "frame": HEX16, "presents": DIGITS, "panel": _ANY},
    "state": {"screen": _ANY, "role": _ANY, "scene": _ANY, "flags": DIGITS, "items": DIGITS},
    "mem": {k: DIGITS for k in ("up_ms", "heap_total", "heap_free", "heap_largest", "heap_min", "stack_size",
                                "stack_free_min", "flash_refused", "formats_refused")} | {"heap_start": HEX8},
    "reset": {"delay_ms": DIGITS},
    "cues": {"n": DIGITS, "list": _ANY},
    # Only tandem-fw-native-test's bridge has this verb (harness/bridge.cpp): the panel's hash,
    # the board's allocation counts and this boot's content opens by kind (which role reader
    # ran). A device or an older bridge answers `err`.
    "native": {"panel": HEX16, "panel_w": DIGITS, "panel_h": DIGITS, "live_n": DIGITS, "live_b": DIGITS,
               "allocs": DIGITS, "heap_total": DIGITS, "heap_free": DIGITS, "pkg_opens": DIGITS,
               "toml_opens": DIGITS, "adv_opens": DIGITS, "card": re.compile(r"^(out|in|mounted)$")},
}


class ProtocolFault(Exception):
    """Base: something the client could not accept. `kind` names it for reports."""
    kind = "fault"


class Timeout(ProtocolFault):
    kind = "timeout"


class LinkClosed(ProtocolFault):
    kind = "link-closed"


class MalformedReply(ProtocolFault):
    kind = "malformed"


class ErrorReply(ProtocolFault):
    kind = "err"

    def __init__(self, reply):
        super().__init__(f"`{reply.verb}` answered err: {reply.tail}")
        self.reply = reply


def fnv1a64(pixels):
    """The protocol's frame hash: every pixel's two bytes, low byte first, row-major."""
    h = FNV_OFFSET
    for p in pixels:
        h = ((h ^ (p & 0xFF)) * FNV_PRIME) & MASK64
        h = ((h ^ (p >> 8)) * FNV_PRIME) & MASK64
    return f"{h:016x}"


def text_hash(rows):
    """`screen`'s hash: FNV-1a 64 of the rows joined by \\n."""
    h = FNV_OFFSET
    for b in "\n".join(rows).encode("latin-1"):
        h = ((h ^ b) * FNV_PRIME) & MASK64
    return f"{h:016x}"


def rle16_decode(data):
    out, i = [], 0
    while i < len(data):
        h = data[i]
        i += 1
        if h < 0x80:
            n = h + 1
            if i + 2 * n > len(data):
                raise ValueError("rle16 literal run past the end")
            out.extend(struct.unpack_from(f"<{n}H", data, i))
            i += 2 * n
        else:
            if i + 2 > len(data):
                raise ValueError("rle16 repeat run past the end")
            (p,) = struct.unpack_from("<H", data, i)
            i += 2
            out.extend([p] * (h - 0x7E))
    return out


def unescape(text):
    """The device's escaping (\\\\, \\xHH, a trailing \\~ for a cut value) back to text."""
    out, i = [], 0
    while i < len(text):
        c = text[i]
        if c == "\\" and i + 1 < len(text):
            n = text[i + 1]
            if n == "\\":
                out.append("\\")
                i += 2
                continue
            if n == "x" and i + 3 < len(text) and re.match(r"[0-9a-fA-F]{2}", text[i + 2:i + 4]):
                out.append(chr(int(text[i + 2:i + 4], 16)))
                i += 4
                continue
            if n == "~":
                out.append("…")
                i += 2
                continue
        out.append(c)
        i += 1
    return "".join(out)


def last_segment(line):
    """The part of a received line from its last "[tandem] " marker on, or the line."""
    k = line.rfind(MARK)
    return line[k:] if k > 0 else line


def parse_fields(text):
    fields = {}
    for word in (text or "").split(" "):
        if "=" in word:
            k, v = word.split("=", 1)
            fields[k] = v
    return fields


class Reply:
    def __init__(self, rid, kind, verb, tail, data):
        self.id, self.kind, self.verb, self.tail, self.data = rid, kind, verb, tail, data
        self.fields = parse_fields(tail)

    def data_of(self, kind):
        return [p for k, p in self.data if k == kind]

    def __repr__(self):
        return f"Reply({self.id} {self.kind} {self.verb} {self.tail!r}, {len(self.data)} data)"


def parse_protocol_line(segment):
    """(id, kind, rest) for a "[tandem] test ..." segment, or None. Raises MalformedReply for a
    protocol line that breaks the line rules (non-printable bytes, no kind)."""
    if not segment.startswith(TEST_PREFIX):
        return None
    if any(not (0x20 <= ord(c) <= 0x7E) for c in segment):
        raise MalformedReply(f"a protocol line with unescaped bytes: {segment!r}")
    body = segment[len(TEST_PREFIX):]
    parts = body.split(" ", 2)
    if len(parts) < 2 or not parts[0] or not parts[1]:
        raise MalformedReply(f"a protocol line without an id and a kind: {segment!r}")
    rest = parts[2] if len(parts) == 3 else ""
    if body.endswith(" ") and len(parts) == 2:
        rest = ""
    return parts[0], parts[1], rest


def validate_terminal(reply, expected_verb):
    if reply.verb != expected_verb:
        raise MalformedReply(f"expected `{expected_verb}`, the terminal line says `{reply.verb}`")
    for name, pattern in REQUIRED.get(expected_verb, {}).items():
        value = reply.fields.get(name)
        if value is None or not pattern.match(value):
            raise MalformedReply(f"`{expected_verb}`'s {name}= is {value!r}: {reply.tail!r}")


def decode_dump(reply):
    """Pixels of a dump reply, after every consistency check (module docstring)."""
    f = reply.fields
    chunks = {}
    for payload in reply.data_of("dump"):
        seq, _, b64 = payload.partition(" ")
        if not DIGITS.match(seq):
            raise MalformedReply(f"a dump chunk without a sequence number: {payload[:40]!r}")
        if int(seq) in chunks:
            raise MalformedReply(f"dump chunk {seq} arrived twice")
        chunks[int(seq)] = b64
    n = int(f["chunks"])
    if sorted(chunks) != list(range(n)):
        raise MalformedReply(f"dump chunks {sorted(chunks)[:8]}... are not 0..{n - 1}")
    try:
        data = b"".join(base64.b64decode(chunks[i], validate=True) for i in range(n))
    except ValueError as e:
        raise MalformedReply(f"a dump chunk is not base64: {e}") from e
    if len(data) != int(f["bytes"]):
        raise MalformedReply(f"dump: {len(data)} bytes, the reply says {f['bytes']}")
    try:
        pixels = rle16_decode(data)
    except (ValueError, struct.error) as e:
        raise MalformedReply(f"dump: rle16 does not decode: {e}") from e
    w, h = int(f["w"]), int(f["h"])
    if len(pixels) != w * h:
        raise MalformedReply(f"dump: {len(pixels)} pixels for {w} x {h}")
    got = fnv1a64(pixels)
    if got != f["hash"]:
        raise MalformedReply(f"dump: the pixels hash to {got}, the reply says {f['hash']}")
    return w, h, pixels


class Client:
    """One host session over a byte stream (read_fd from the device, write_fd to it)."""

    def __init__(self, read_fd, write_fd, transcript=None, first_id=100):
        self.read_fd, self.write_fd = read_fd, write_fd
        self.buf = b""
        self.log = transcript
        self.next_id = first_id
        self.round_trips = 0
        self.lines_in = 0
        self.boot = None              # the boot id of the device we are talking to
        self.expected_boot_change = False
        self.boots_seen = []          # every distinct boot id, in order
        self.unexpected_boots = []    # boot ids that appeared without our `reset`
        self.stray = 0                # protocol lines for ids we were not waiting for
        self.cut_segments = 0         # remains of cut or stray lines before a marker
        self.status_lines = []        # every status line (for summaries)

    # --- bytes and lines -------------------------------------------------------------------

    def _note(self, direction, text):
        if self.log is not None:
            self.log.write(f"{time.monotonic():.3f} {direction} {text}\n")

    def send(self, text):
        self._note("<", repr(text))
        data = text.encode("ascii")
        try:
            while data:
                n = os.write(self.write_fd, data)
                data = data[n:]
        except (BrokenPipeError, OSError) as e:
            raise LinkClosed(f"cannot write to the device: {e}") from e

    def line(self, deadline):
        while b"\n" not in self.buf:
            left = deadline - time.monotonic()
            if left <= 0:
                raise Timeout("no complete line before the deadline")
            ready = select.select([self.read_fd], [], [], min(left, 0.5))[0]
            if not ready:
                continue
            try:
                chunk = os.read(self.read_fd, 65536)
            except OSError as e:
                raise LinkClosed(f"read failed: {e}") from e
            if not chunk:
                raise LinkClosed("the device's output ended")
            self.buf += chunk
        raw, self.buf = self.buf.split(b"\n", 1)
        text = raw.decode("latin-1").rstrip("\r")
        self.lines_in += 1
        self._note(">", text)
        seg = last_segment(text)
        if seg is not text:
            self.cut_segments += 1
        self._watch_boot(seg)
        return seg

    def _watch_boot(self, seg):
        m = STATUS_BOOT.match(seg)
        if m:
            self.status_lines.append(seg)
            self._saw_boot(m.group(1))

    def _saw_boot(self, boot):
        if boot == self.boot:
            return
        if boot not in self.boots_seen:
            self.boots_seen.append(boot)
        if self.boot is not None and not self.expected_boot_change:
            self.unexpected_boots.append(boot)
        self.boot = boot
        self.expected_boot_change = False

    # --- commands --------------------------------------------------------------------------

    def _new_id(self):
        rid = self.next_id
        self.next_id = self.next_id + 1 if self.next_id < 99_999_999 else 1
        return rid

    def _collect(self, rid, deadline):
        data = []
        while True:
            seg = self.line(deadline)
            parsed = parse_protocol_line(seg)
            if parsed is None:
                continue
            pid, kind, rest = parsed
            if pid != str(rid):
                self.stray += 1
                continue
            if kind in ("ok", "err"):
                verb, _, tail = rest.partition(" ")
                return Reply(pid, kind, verb, tail, data)
            data.append((kind, rest))

    def resync(self, timeout=10.0):
        """Spec: CR LF ends any unfinished line, then hello with a fresh id; every line before
        its reply is discarded. Returns hello's fields."""
        rid = self._new_id()
        self.send(f"\r\n@tandem {rid} hello\n")
        self.round_trips += 1
        reply = self._collect(rid, time.monotonic() + timeout)
        if reply.kind != "ok":
            raise ErrorReply(reply)
        validate_terminal(reply, "hello")
        self._saw_boot(reply.fields["boot"])
        return reply.fields

    def cmd(self, text, timeout=30.0, check=True):
        """Sends one command and returns its Reply. With check, an `err` raises ErrorReply and
        the terminal line is validated for its verb."""
        rid = self._new_id()
        self.send(f"@tandem {rid} {text}\n")
        self.round_trips += 1
        reply = self._collect(rid, time.monotonic() + timeout)
        verb = text.split(" ", 1)[0]
        if check:
            if reply.kind != "ok":
                raise ErrorReply(reply)
            validate_terminal(reply, verb)
        if verb == "reset" and reply.kind == "ok":
            self.expected_boot_change = True
        if verb == "hello" and reply.kind == "ok":
            self._saw_boot(reply.fields.get("boot"))
        return reply

    def wait_for(self, pattern, timeout=10.0):
        deadline = time.monotonic() + timeout
        rx = re.compile(pattern)
        while True:
            seg = self.line(deadline)
            if rx.search(seg):
                return seg

    # --- the observations the suite uses ---------------------------------------------------

    def state(self, timeout=10.0):
        r = self.cmd("state", timeout)
        f = r.fields
        return {"screen": f["screen"], "role": f["role"], "scene": f["scene"],
                "flags": sorted(r.data_of("flag")), "items": sorted(r.data_of("item")),
                "adventure": next(iter(r.data_of("adventure")), None),
                "error": next(iter(r.data_of("error")), None), "truncated": f.get("truncated") == "1"}

    def screen(self, timeout=10.0):
        r = self.cmd("screen", timeout)
        rows = []
        for payload in r.data_of("line"):
            num, _, text = payload.partition(" ")
            if not DIGITS.match(num):
                raise MalformedReply(f"a screen row without a number: {payload!r}")
            rows.append((int(num), unescape(text)))
        rows.sort()
        if [n for n, _ in rows] != list(range(len(rows))):
            raise MalformedReply(f"screen rows {[n for n, _ in rows]} are not consecutive")
        if len(rows) != int(r.fields["rows"]):
            raise MalformedReply(f"screen: {len(rows)} rows, the reply says {r.fields['rows']}")
        return {"rows": [t for _, t in rows], "source": r.fields["source"], "hash": r.fields["hash"],
                "truncated": r.fields.get("truncated") == "1"}

    def frame(self, timeout=10.0):
        return self.cmd("frame", timeout).fields

    def dump(self, timeout=60.0, attempts=3):
        """(fields, w, h, pixels). Dumps again on `err dump changed` (the spec's advice)."""
        last = None
        for _ in range(attempts):
            r = self.cmd("dump", timeout, check=False)
            if r.kind == "err" and r.verb == "dump" and r.tail.startswith("changed"):
                last = r
                continue
            if r.kind != "ok":
                raise ErrorReply(r)
            validate_terminal(r, "dump")
            w, h, pixels = decode_dump(r)
            return r.fields, w, h, pixels
        raise ErrorReply(last)

    def mem(self, timeout=10.0):
        return self.cmd("mem", timeout).fields

    def native(self, action="", timeout=10.0):
        """The bridge's own verb: the panel's hash, the board's allocation counts, content
        opens and the card's state; `action` changes the board first (card-out, card-in,
        content-read-errors N, role-read-errors N, save-write-errors N, save-read-errors N). Raises ErrorReply
        where there is no such verb (a device, an older bridge) or no such action."""
        return self.cmd("native" + (f" {action}" if action else ""), timeout).fields

    def sync(self, timeout_ms=20000, quiet_ms=None):
        arg = f"sync {timeout_ms}" + (f" {quiet_ms}" if quiet_ms else "")
        return self.cmd(arg, timeout=timeout_ms / 1000.0 + 10).fields

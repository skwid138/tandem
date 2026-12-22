"""A fault-injecting byte proxy between the native device's output and the host's client.

The device (tandem-fw-native-test --serial-stdio) writes whole lines; the proxy reads them
from one file descriptor, applies the armed faults, and writes the result to another. The
firmware is unchanged: every fault is on the wire.

Faults, each armed for the next device line that matches a regex (or any line):
  truncate  keep the first `keep` bytes of the line, then its newline
  garbage   insert `count` seeded random bytes (no newline) before the line, then a newline
  corrupt   replace `count` bytes inside the line, after the "[tandem] test <id> " prefix
            (or, with start_after, inside the run of `alphabet` characters after that text),
            with other seeded characters from `alphabet` (default: base64's lower half)
  partial   insert a stray, unterminated line (`text`) right before the line
  duplicate send the line twice
  delay     hold the line (and everything after it) back for `seconds`
  drop      swallow the line
A rule fires `times` times (default once) and then disarms. The transform is a pure function
of the rules, the seed and the lines (LineFaults), so tests can drive it without processes;
Pump runs it on a thread.
"""

import os
import random
import re
import threading

KINDS = ("truncate", "garbage", "corrupt", "partial", "duplicate", "delay", "drop")


class Rule:
    def __init__(self, kind, match=None, times=1, **params):
        if kind not in KINDS:
            raise ValueError(f"unknown fault {kind!r}")
        self.kind = kind
        self.match = re.compile(match.encode("latin-1")) if isinstance(match, str) else match
        self.times = times
        self.params = params
        self.fired = 0

    def wants(self, line):
        return self.fired < self.times and (self.match is None or self.match.search(line) is not None)

    def __repr__(self):
        return f"Rule({self.kind}, {self.match.pattern if self.match else None!r}, fired {self.fired}/{self.times})"


class LineFaults:
    """The pure transform: one device line (bytes, with its \\n) in, a list of
    (delay_seconds, bytes) out."""

    def __init__(self, seed=0):
        self.rules = []
        self.rng = random.Random(seed)
        self.log = []  # (kind, line excerpt) for every fault that fired
        self.lock = threading.Lock()

    def arm(self, rule):
        with self.lock:
            self.rules.append(rule)
        return rule

    def pending(self):
        with self.lock:
            return [r for r in self.rules if r.fired < r.times]

    def apply(self, line):
        with self.lock:
            rule = next((r for r in self.rules if r.wants(line)), None)
            if rule is None:
                return [(0.0, line)]
            rule.fired += 1
            self.log.append((rule.kind, line[:60].decode("latin-1")))
            return self._fault(rule, line)

    def _fault(self, rule, line):
        p, k = rule.params, rule.kind
        body = line[:-1] if line.endswith(b"\n") else line
        if k == "truncate":
            return [(0.0, body[: p.get("keep", len(body) // 2)] + b"\n")]
        if k == "garbage":
            junk = bytes(self.rng.choice([b for b in range(256) if b not in (10, 13)]) for _ in range(p.get("count", 24)))
            return [(0.0, junk + b"\n"), (0.0, line)]
        if k == "corrupt":
            m = re.match(rb"\[tandem\] test \S+ ", body)
            start = m.end() if m else 0
            if "start_after" in p:
                j = body.find(p["start_after"].encode("latin-1"), start)
                start = j + len(p["start_after"]) if j >= 0 else start
            alphabet = p.get("alphabet", "0123456789abcdefghijklmnopqrstuvwxyz+/").encode("latin-1")
            end = start
            while end < len(body) and (body[end:end + 1] in alphabet or "start_after" not in p):
                end += 1
            chars = bytearray(body)
            span = list(range(start, end))
            for i in self.rng.sample(span, min(p.get("count", 4), len(span))):
                chars[i] = self.rng.choice([c for c in alphabet if c != chars[i]])
            return [(0.0, bytes(chars) + b"\n")]
        if k == "partial":
            return [(0.0, p["text"].encode("latin-1")), (0.0, line)]
        if k == "duplicate":
            return [(0.0, line), (0.0, line)]
        if k == "delay":
            return [(float(p["seconds"]), line)]
        if k == "drop":
            return []
        raise AssertionError(k)


class Pump:
    """Reads the device's lines from src_fd and writes the transformed bytes to dst_fd, on a
    daemon thread. Ends at the device's EOF (then closes dst_fd) or on stop()."""

    def __init__(self, src_fd, dst_fd, faults):
        self.src_fd, self.dst_fd, self.faults = src_fd, dst_fd, faults
        self.stopped = threading.Event()
        self.thread = threading.Thread(target=self._run, name="fault-proxy", daemon=True)
        self.bytes_in = 0
        self.bytes_out = 0

    def start(self):
        self.thread.start()
        return self

    def stop(self):
        self.stopped.set()

    def _write(self, data):
        while data and not self.stopped.is_set():
            try:
                n = os.write(self.dst_fd, data)
            except OSError:
                self.stopped.set()
                return
            self.bytes_out += n
            data = data[n:]

    def _run(self):
        buf = b""
        try:
            while not self.stopped.is_set():
                try:
                    chunk = os.read(self.src_fd, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                self.bytes_in += len(chunk)
                buf += chunk
                while b"\n" in buf and not self.stopped.is_set():
                    line, buf = buf.split(b"\n", 1)
                    for delay, data in self.faults.apply(line + b"\n"):
                        if delay > 0:
                            self.stopped.wait(delay)
                        self._write(data)
            if buf and not self.stopped.is_set():
                self._write(buf)  # the device's last, unterminated bytes
        finally:
            try:
                os.close(self.dst_fd)
            except OSError:
                pass

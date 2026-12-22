#!/usr/bin/env -S python3 -I -B
"""A stand-in for tandem-fw-native-test that breaks one thing on purpose, for negative controls.

A suite runs it in place of the real binary (`--native native_wrapper.py`). It forks one
relay process, then replaces itself with the real binary (EVIDENCE_REAL), so the process the
suite starts, signals and waits for is the real one: a SIGKILL is still a power cut, an exit
code is still the binary's, and `reset` still re-executes it in place. The relay sits on the
binary's stdin and stdout and applies one fault (EVIDENCE_FAULT):

  flip-frame-hash   the last hex digit of every `frame` reply's hash= changes
  zero-frame        every `frame` reply says w=0 h=0
  last-screen-row   the last row of every `screen` reply gains a character, and the reply's
                    hash= is recomputed to match, so only a comparison with a reference sees it
  silent-reboot     before the Nth command matching EVIDENCE_REBOOT_ON (a command's text, default
                    "text 2"; N from EVIDENCE_REBOOT_AT, default 3) in power-on
                    EVIDENCE_REBOOT_POWERON (default 1; the NN of --serial-log's serial-NN.log)
                    reaches the device, the relay sends it a `reset` the suite didn't ask for,
                    waits for the new boot's status line (ev=boot), then forwards the command.
                    The reply to that `reset` is dropped: what the suite can see is the boot's
                    status line and a device that starts again on the library. With
                    EVIDENCE_REBOOT_ON=reset, the reboot lands just before one the suite asked
                    for, the hardest kind to notice
  none              nothing (the wrapper itself, as a control of the controls)

Each power-on is a new wrapper process, so the reboot fires at most once per power-on. The
relay ends when the binary's stdout closes. Python standard library only; no device.
"""

import os
import re
import sys
import threading

FRAME = re.compile(rb"^(.*\[tandem\] test \d+ ok frame .*?\bhash=[0-9a-f]{15})([0-9a-f])(.*)$")
FRAME_W = re.compile(rb"(?<= )w=\d+")
FRAME_H = re.compile(rb"(?<= )h=\d+")
ROW = re.compile(rb"^(.*\[tandem\] test (\d+) line (\d+) )(.*)$")
SCREEN = re.compile(rb"^(.*\[tandem\] test (\d+) ok screen .*?\bhash=)([0-9a-f]{16})(.*)$")
COMMAND = re.compile(rb"@tandem \d+ (.*?)\r?$")
BOOT = re.compile(rb"\bev=boot\b")
FNV_OFFSET, FNV_PRIME, MASK64 = 0xCBF29CE484222325, 0x100000001B3, (1 << 64) - 1
REBOOT_ID = b"99999990"
INJECTED = re.compile(rb"\[tandem\] test " + REBOOT_ID + rb" ")


def flip_hex(digit):
    return b"%x" % ((int(digit, 16) + 1) % 16)


def flip_frame_hash(line):
    m = FRAME.match(line)
    return m.group(1) + flip_hex(m.group(2)) + m.group(3) if m else line


def zero_frame(line):
    if not FRAME.match(line):
        return line
    return FRAME_H.sub(b"h=0", FRAME_W.sub(b"w=0", line))


def unescape(text):
    """The device's payload escaping (test-build.md): \\\\, \\xHH, and \\~ for a cut value."""
    out, i = [], 0
    while i < len(text):
        if text[i] == "\\" and i + 1 < len(text):
            n = text[i + 1]
            if n == "\\":
                out.append("\\")
                i += 2
                continue
            if n == "x" and re.match(r"[0-9a-fA-F]{2}$", text[i + 2:i + 4]):
                out.append(chr(int(text[i + 2:i + 4], 16)))
                i += 4
                continue
            if n == "~":
                out.append("\u2026")
                i += 2
                continue
        out.append(text[i])
        i += 1
    return "".join(out)


def text_hash(rows):
    """`screen`'s hash: FNV-1a 64 over the unescaped rows joined by newlines (test-build.md)."""
    h = FNV_OFFSET
    for b in "\n".join(rows).encode("latin-1"):
        h = ((h ^ b) * FNV_PRIME) & MASK64
    return b"%016x" % h


class ScreenRewriter:
    """Holds a screen reply's row lines until its terminal line, then emits them with the last
    row changed and the terminal's hash= recomputed over the changed rows."""

    def __init__(self):
        self.rows = {}  # id -> [(number, prefix, text)]

    def feed(self, line):
        m = ROW.match(line)
        if m:
            self.rows.setdefault(m.group(2), []).append((int(m.group(3)), m.group(1), m.group(4)))
            return []
        m = SCREEN.match(line)
        if not m or m.group(2) not in self.rows:
            return [line]
        held = sorted(self.rows.pop(m.group(2)))
        last = held[-1][0]
        out, texts = [], []
        for number, prefix, text in held:
            if number == last:
                text += b"Z"
            texts.append(unescape(text.decode("latin-1")))
            out.append(prefix + text)
        return out + [m.group(1) + text_hash(texts) + m.group(4)]


class Relay:
    def __init__(self, fault, to_device, from_device, power_on):
        self.fault, self.to_device, self.from_device = fault, to_device, from_device
        self.booted = threading.Event()
        self.seen = 0
        self.reboot_on = os.environ.get("EVIDENCE_REBOOT_ON", "text 2").encode()
        self.reboot_at = int(os.environ.get("EVIDENCE_REBOOT_AT", "3"))
        self.armed = fault == "silent-reboot" and power_on == int(os.environ.get("EVIDENCE_REBOOT_POWERON", "1"))
        self.screens = ScreenRewriter()

    def write_device(self, data):
        while data:
            data = data[os.write(self.to_device, data):]

    def reboot_first(self, line):
        """True once: this line is the Nth matching command, so the device reboots before it."""
        m = COMMAND.search(line)
        if not m or m.group(1).strip() != self.reboot_on:
            return False
        self.seen += 1
        return self.seen == self.reboot_at

    def host_to_device(self):
        """The suite's bytes to the device. While armed, whole lines (the client sends each
        command whole); the reboot goes in before the command that triggers it."""
        pending = b""
        while True:
            try:
                chunk = os.read(0, 65536)
            except OSError:
                break
            if not chunk:
                break
            try:
                if not self.armed:
                    self.write_device(chunk)
                    continue
                pending += chunk
                *lines, pending = pending.split(b"\n")
                for ln in lines:
                    if self.armed and self.reboot_first(ln):
                        self.armed = False
                        self.booted.clear()
                        self.write_device(b"@tandem " + REBOOT_ID + b" reset\n")
                        self.booted.wait(timeout=15)
                    self.write_device(ln + b"\n")
                if not self.armed and pending:
                    self.write_device(pending)
                    pending = b""
            except OSError:
                break
        os.close(self.to_device)

    def on_line(self, line):
        if self.fault == "flip-frame-hash":
            return [flip_frame_hash(line)]
        if self.fault == "zero-frame":
            return [zero_frame(line)]
        if self.fault == "last-screen-row":
            return self.screens.feed(line)
        if self.fault == "silent-reboot":
            if INJECTED.search(line):
                return []
            if BOOT.search(line):
                self.booted.set()
        return [line]

    def device_to_host(self):
        buf = b""
        while True:
            try:
                chunk = os.read(self.from_device, 65536)
            except OSError:
                break
            if not chunk:
                break
            buf += chunk
            *lines, buf = buf.split(b"\n")
            out = b"".join(x + b"\n" for ln in lines for x in self.on_line(ln))
            try:
                if out:
                    os.write(1, out)
            except OSError:
                break
        if buf:
            try:
                os.write(1, buf)
            except OSError:
                pass


def power_on_number(argv):
    for i, a in enumerate(argv):
        if a == "--serial-log" and i + 1 < len(argv):
            m = re.search(r"serial-(\d+)\.log$", argv[i + 1])
            if m:
                return int(m.group(1))
    return 0


def main():
    real = os.environ.get("EVIDENCE_REAL")
    fault = os.environ.get("EVIDENCE_FAULT", "none")
    if not real or not os.access(real, os.X_OK):
        print("native_wrapper: EVIDENCE_REAL must name the real tandem-fw-native-test", file=sys.stderr)
        return 3
    if fault not in ("none", "flip-frame-hash", "zero-frame", "last-screen-row", "silent-reboot"):
        print(f"native_wrapper: unknown EVIDENCE_FAULT {fault!r}", file=sys.stderr)
        return 2
    argv = sys.argv[1:]
    in_r, in_w = os.pipe()
    out_r, out_w = os.pipe()
    if os.fork() == 0:
        os.close(in_r)
        os.close(out_w)
        relay = Relay(fault, in_w, out_r, power_on_number(argv))
        threading.Thread(target=relay.host_to_device, daemon=True).start()
        relay.device_to_host()  # ends when the binary's stdout closes (it exited or was killed)
        os._exit(0)
    os.close(in_w)
    os.close(out_r)
    os.dup2(in_r, 0)
    os.dup2(out_w, 1)
    os.close(in_r)
    os.close(out_w)
    os.execv(real, [real] + argv)


if __name__ == "__main__":
    sys.exit(main())

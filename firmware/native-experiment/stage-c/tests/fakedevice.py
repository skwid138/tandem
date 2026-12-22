"""A scripted stand-in for the device, for the client's tests: it reads command lines from
one pipe and answers through another, as a handler decides. Not a model of the firmware."""

import os
import re
import threading

CMD = re.compile(r"@tandem (\d+) (\S+)(?: (.*))?$")


class FakeDevice:
    """handler(rid, verb, args) -> bytes to write (or None to stay silent)."""

    def __init__(self, handler):
        self.handler = handler
        self.h2d_r, self.h2d_w = os.pipe()   # host -> device
        self.d2h_r, self.d2h_w = os.pipe()   # device -> host
        self.commands = []
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        buf = b""
        while True:
            try:
                chunk = os.read(self.h2d_r, 4096)
            except OSError:
                return
            if not chunk:
                return
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                m = CMD.search(line.decode("latin-1").strip("\r"))
                if not m:
                    continue
                self.commands.append((m.group(2), m.group(3)))
                out = self.handler(m.group(1), m.group(2), m.group(3) or "")
                if out:
                    self.write(out)

    def write(self, data):
        try:
            os.write(self.d2h_w, data)
        except OSError:
            pass

    def hang_up(self):
        os.close(self.d2h_w)

    def close(self):
        for fd in (self.h2d_w, self.d2h_r):
            try:
                os.close(fd)
            except OSError:
                pass


def hello_line(rid, boot="0000abcd", reset="poweron"):
    return (f"[tandem] test {rid} ok hello proto=2 fw=0.1.0-native-test boot={boot} reset={reset} "
            f"mode=playing up_ms=5\n").encode()

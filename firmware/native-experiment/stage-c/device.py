"""The native test build as a device the suite can power, cut, freeze and talk to.

One NativeDevice is one card (a host directory) and, over time, several processes: a fresh
process on the same card is a power cycle (new RAM, new virtual clock, reset=poweron, a new
boot id); the protocol's `reset` re-executes the process in place (reset=sw). The device's
output can pass through a fault proxy (faultproxy.Pump) before the client reads it. Every
process appends the content files it opens to one content log (`--content-log`), the
evidence of which role reader ran (backend.py).
"""

import os
import signal
import subprocess

from faultproxy import LineFaults, Pump
from protocol import Client


class NativeDevice:
    def __init__(self, binary, card, workdir, pace=0.0, seed=1, extra_args=()):
        self.binary = os.path.abspath(binary)
        self.card = card
        self.workdir = workdir
        self.pace = pace
        self.seed = seed
        self.extra_args = list(extra_args)
        self.proc = None
        self.client = None
        self.faults = None
        self.pump = None
        self.power_ons = 0
        self.exit_codes = []
        self.content_log = os.path.join(workdir, "content-opens.log")
        self._transcript = open(os.path.join(workdir, "transcript.log"), "a", encoding="latin-1")
        self._stderr = open(os.path.join(workdir, "device-stderr.log"), "ab")

    def boot_id_for(self, n):
        # A distinct, reproducible boot id per power-on (the bridge's --boot-id).
        return f"{(self.seed * 2654435761 + n * 40503) & 0xFFFFFFFF:08x}"

    def power_on(self, proxy=False, once_args=(), reset_reason="poweron"):
        """Starts a process on the card. once_args apply to this power-on only. Returns the Client."""
        if self.proc is not None and self.proc.poll() is None:
            raise RuntimeError("the device is already on")
        self.power_ons += 1
        argv = [self.binary, "--sd", self.card, "--serial-stdio", "--pace", str(self.pace),
                "--serial-log", os.path.join(self.workdir, f"serial-{self.power_ons:02d}.log"),
                "--boot-id", self.boot_id_for(self.power_ons), "--reset-reason", reset_reason,
                "--content-log", self.content_log, *self.extra_args, *once_args]
        self._transcript.write(f"# power-on {self.power_ons}: {' '.join(os.path.basename(a) if a == self.binary else a for a in argv[1:])}\n")
        self.proc = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self._stderr,
                                     bufsize=0, start_new_session=True)
        read_fd = self.proc.stdout.fileno()
        self.faults, self.pump = None, None
        if proxy:
            r, w = os.pipe()
            self.faults = LineFaults(seed=self.seed * 7919 + self.power_ons)
            self.pump = Pump(read_fd, w, self.faults).start()
            read_fd = r
            self._proxy_read = r
        self.client = Client(read_fd, self.proc.stdin.fileno(), self._transcript,
                             first_id=1000 * self.power_ons + 1)
        return self.client

    @property
    def pid(self):
        return self.proc.pid if self.proc else None

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def signal(self, sig):
        if self.alive():
            os.kill(self.proc.pid, sig)

    def freeze(self):
        self.signal(signal.SIGSTOP)

    def thaw(self):
        self.signal(signal.SIGCONT)

    def wait_exit(self, timeout):
        """The process's exit code, or None if it is still running after `timeout` seconds."""
        try:
            code = self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            return None
        self.exit_codes.append(code)
        return code

    def power_off(self, how="unplug", timeout=5.0):
        """unplug: SIGKILL (power gone at once). end: close the port (the bridge exits 0).
        Returns the exit code."""
        if self.proc is None:
            return None
        code = None
        if self.alive():
            if how == "end":
                try:
                    self.proc.stdin.close()
                except OSError:
                    pass
                code = self.wait_exit(timeout)
            if code is None:
                self.thaw()
                self.signal(signal.SIGKILL)
                code = self.wait_exit(timeout)
        else:
            code = self.proc.returncode
        self._close_link()
        return code

    def _close_link(self):
        if self.pump is not None:
            self.pump.stop()
            try:
                os.close(self._proxy_read)
            except OSError:
                pass
            self.pump = None
        for f in (self.proc.stdin, self.proc.stdout):
            try:
                f.close()
            except (OSError, ValueError):
                pass

    def inject(self, text):
        """Bytes to the device that the client did not send (an outside party)."""
        os.write(self.proc.stdin.fileno(), text.encode("ascii"))

    def close(self):
        if self.proc is not None:
            self.power_off("unplug")
        self._transcript.close()
        self._stderr.close()


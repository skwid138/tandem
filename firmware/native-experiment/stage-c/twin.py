"""The host reference for one native card: the same keys, boot by boot, through
tandem-stagec-oracle (frame hash, screen text and snapshot at every mark) and tandem-headless
(the frame at each boot's end, and the saves it leaves).

A native session is a list of boots. Within a boot the suite records the keys it sends
(`keys`) and the points it observes (`mark`); a `reset` or a power cycle ends the boot
(`end_boot`), and the next boot of the oracle starts a new Game over the same saves, as the
device starts over on the same card. `peek` plays the current boot so far on a copy of the
saves it started from, so a case can compare before its boot ends. Both references keep
their own saves and play the same keys, so after every boot their last frames and their
save files must agree: the cross-checks catch an oracle that drifted from tandem-headless.

Native commands map to key-script words: `text X` -> type:X, `key a b` -> a b, `sync` ->
wait:<SETTLE_MS>. Observation commands add nothing.

With compiled=True both references read every role from its compiled package, as the
compiled-content firmware does (the oracle's and tandem-headless's --compiled), and every
oracle run must say it did.
"""

import json
import os
import shutil
import subprocess

import pngio
from protocol import fnv1a64

SETTLE_MS = 60000  # longer than any reveal in the fixture or the reference adventures


def words_for(command):
    verb, _, args = command.partition(" ")
    # ekey/etext put the same events in through the engine seam instead of the keyboard
    # controller (docs/research/test-build.md): the same keys for the reference.
    if verb in ("text", "etext"):
        if not args:
            return []
        return [f'"type:{args}"'] if (" " in args or '"' in args or "\\" in args) else [f"type:{args}"]
    if verb in ("key", "ekey"):
        return args.split()
    if verb == "sync":
        return [f"wait:{SETTLE_MS}"]
    return []


def tree(root):
    """{relative path: bytes} of every file under root ({} if root doesn't exist)."""
    out = {}
    for base, _, files in os.walk(root):
        for name in files:
            path = os.path.join(base, name)
            with open(path, "rb") as f:
                out[os.path.relpath(path, root)] = f.read()
    return out


def screen_rows(screen_text):
    rows = screen_text.split("\n")
    if rows and rows[-1] == "":
        rows.pop()
    return rows


class Twin:
    def __init__(self, oracle, headless, content_root, workdir, compiled=False, headless_check=True):
        self.oracle, self.headless = oracle, headless
        self.content = content_root
        self.compiled = compiled
        # False: no tandem-headless cross-check (its --compiled compiles a package from the TOML
        # beside it, so it can't show a card whose packages are missing); the oracle alone.
        self.headless_check = headless_check
        self.crosschecks_skipped = 0
        self.readers = set()    # "compiled" or "toml", as each oracle run reported it
        self.dir = workdir
        self.disabled = oracle is None or headless is None
        os.makedirs(workdir, exist_ok=True)
        self.boot = 0
        self.snap = os.path.join(workdir, "saves-000")  # the oracle's saves at this boot's start
        os.makedirs(self.snap)
        self.headless_saves = os.path.join(workdir, "headless-saves")
        os.makedirs(self.headless_saves)
        self.segments = []      # [(label or None, [words])] of the current boot
        self.current = []
        self.results = {}       # label -> oracle segment (boots that ended)
        self.crosschecks = []   # (what, ok, detail)
        self.peeks = 0

    def keys(self, command):
        self.current.extend(words_for(command))

    def mark(self, label):
        if label in self.results or any(l == label for l, _ in self.segments):
            raise ValueError(f"mark {label} twice")
        self.segments.append((label, self.current))
        self.current = []

    def _oracle(self, saves, segments, png_dir):
        argv = [self.oracle, "--content", self.content, "--saves", saves, "--png-dir", png_dir]
        if self.compiled:
            argv.append("--compiled")
        for _, words in segments:
            argv += ["--segment", " ".join(words)]
        r = subprocess.run(argv, capture_output=True, text=True, timeout=600)
        if r.returncode != 0:
            raise RuntimeError(f"the oracle failed ({r.returncode}): {r.stderr.strip()[:300]}")
        doc = json.loads(r.stdout)
        reader = {True: "compiled", False: "toml"}.get(doc.get("compiledRoles"), "unknown")
        self.readers.add(reader)
        if reader != ("compiled" if self.compiled else "toml"):
            raise RuntimeError(f"the oracle read roles as {reader}, asked for "
                               f"{'compiled' if self.compiled else 'toml'}")
        return doc["segments"]

    def peek(self):
        """{label: oracle segment} for every mark so far, without ending the boot."""
        if self.disabled:
            return {}
        out = dict(self.results)
        marked = list(self.segments)
        if not marked:
            return out
        self.peeks += 1
        d = os.path.join(self.dir, f"peek-{self.peeks:03d}")
        saves = os.path.join(d, "saves")
        shutil.copytree(self.snap, saves)
        for (label, _), seg in zip(marked, self._oracle(saves, marked, d)):
            if label is not None:
                out[label] = seg
        return out

    def what_if(self, commands):
        """The saves tree if this boot went on with `commands`, played on a scratch copy: the
        boot itself is unchanged. ({} with no oracle.)"""
        if self.disabled:
            return {}
        words = [w for cmd in commands for w in words_for(cmd)]
        segments = list(self.segments) + [(None, self.current + words)]
        self.peeks += 1
        d = os.path.join(self.dir, f"what-if-{self.peeks:03d}")
        saves = os.path.join(d, "saves")
        shutil.copytree(self.snap, saves)
        self._oracle(saves, segments, d)
        return tree(saves)

    def end_boot(self):
        """Plays the boot through both references (its saves become the next boot's)."""
        if self.current:
            self.segments.append((None, self.current))
            self.current = []
        segments, self.segments = self.segments, []
        if not segments or self.disabled:
            return []
        self.boot += 1
        d = os.path.join(self.dir, f"boot-{self.boot:03d}")
        os.makedirs(d)
        saves = os.path.join(self.dir, f"saves-{self.boot:03d}")
        shutil.copytree(self.snap, saves)
        played = self._oracle(saves, segments, d)
        self.snap = saves
        for (label, _), seg in zip(segments, played):
            if label is not None:
                self.results[label] = seg
        keys_path = os.path.join(d, "keys")
        with open(keys_path, "w", encoding="utf-8") as f:
            f.write(" ".join(w for _, words in segments for w in words) + "\n")
        if not self.headless_check:
            self.crosschecks_skipped += 1
            return played
        png = os.path.join(d, "headless-final.png")
        h = subprocess.run([self.headless, "play", "--library", "--content", self.content, "--saves",
                            self.headless_saves, "--keys-file", keys_path, "--screenshot", png]
                           + (["--compiled"] if self.compiled else []),
                           capture_output=True, text=True, timeout=600)
        if h.returncode not in (0, 1) or not os.path.exists(png):
            raise RuntimeError(f"tandem-headless failed ({h.returncode}): {h.stderr.strip()[:300]}")
        try:
            headless_compiled = json.loads(h.stdout).get("compiled", False) is True
        except ValueError:
            headless_compiled = None
        if headless_compiled is not self.compiled:
            raise RuntimeError(f"tandem-headless played compiled={headless_compiled}, asked for {self.compiled}")
        self.readers.add("headless-compiled" if self.compiled else "headless-toml")
        _, _, pixels = pngio.read_rgb565(png)
        headless_hash = fnv1a64(pixels)
        last = played[-1]
        self.crosschecks.append((f"boot {self.boot}: oracle frame = tandem-headless frame",
                                 last["frameHash"] == headless_hash, f"oracle {last['frameHash']} headless {headless_hash}"))
        same = tree(saves) == tree(self.headless_saves)
        self.crosschecks.append((f"boot {self.boot}: oracle saves = tandem-headless saves", same,
                                 "" if same else f"oracle {sorted(tree(saves))} headless {sorted(tree(self.headless_saves))}"))
        return played

    def saves_tree(self):
        return tree(self.snap)

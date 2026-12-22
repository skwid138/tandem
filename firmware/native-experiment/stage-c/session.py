"""One native card and its reference twin: power, commands, observations and comparisons.

A Session owns a card (a host directory staged with adventures), the NativeDevice that runs
on it, and a Twin that plays the same keys on the host references. Cases drive it through
`do` (an input or wait, mirrored to the twin), `look` (observe and mark a comparison point),
`reset` and `cycle` (a software reset or a power cycle: both end a boot of the twin), and
`compare` (native against reference at the marks, with PNGs when frames differ).
"""

import os
import re
import shutil

import backend
import pngio
from device import NativeDevice
from protocol import ProtocolFault, fnv1a64, text_hash
from twin import Twin, screen_rows, tree

# The bridge's own records of a session's boots: each boot prints a status line with
# ev=boot into its power-on's serial-NN.log (an in-place reset appends to it), and each
# esp_restart() prints this line to device-stderr.log before the process boots again.
SERIAL_BOOT = re.compile(r"\[tandem\] status .*\bev=boot\b.*\bboot=([0-9a-f]{8})\b")
RESTART_LINE = "native: esp_restart()"


def boot_records(folder):
    """(boot ids in the order the serial logs show them, number of esp_restart() calls)."""
    boots = []
    for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
        if name.startswith("serial-") and name.endswith(".log"):
            with open(os.path.join(folder, name), encoding="latin-1") as f:
                for ln in f:
                    m = SERIAL_BOOT.search(ln)
                    if m and m.group(1) not in boots:
                        boots.append(m.group(1))
    restarts = 0
    path = os.path.join(folder, "device-stderr.log")
    if os.path.exists(path):
        with open(path, encoding="latin-1") as f:
            restarts = sum(1 for ln in f if ln.startswith(RESTART_LINE))
    return boots, restarts


def audit_boots(boots, restarts, power_ons, resets, seen=()):
    """What the bridge recorded against what the session caused: every power-on boots once,
    and every reset the session caused (asked for, or injected on purpose) restarts once and
    boots once. A boot the client never read (a reboot after its last command, a status line
    lost, a restart killed by a planned unplug before it printed) shows here."""
    problems = []
    if restarts != resets:
        problems.append(f"the device restarted {restarts} time(s) (device-stderr.log), the session caused {resets}")
    if len(boots) != power_ons + resets:
        unread = [b for b in boots if b not in seen]
        problems.append(f"{len(boots)} boot(s) in the serial logs, the session made {power_ons + resets}"
                        + (f"; never read: {unread[:4]}" if unread else ""))
    return problems


def stage_card(card, adventures_root):
    dest = os.path.join(card, "tandem", "adventures")
    os.makedirs(dest)
    for name in sorted(os.listdir(adventures_root)):
        shutil.copytree(os.path.join(adventures_root, name), os.path.join(dest, name))


class Session:
    """binary: the test build to run (default: the suite's --native); compiled: whether the
    references read compiled packages (default: the suite's backend is d2); expect: the
    backend this session's firmware must show (default: the suite's); headless_check: whether
    tandem-headless cross-checks the oracle at each boot's end (Twin)."""

    def __init__(self, run, name, variant="stagec", proxy=False, extra_args=(), binary=None, compiled=None,
                 expect=None, headless_check=True):
        self.run = run
        self.name = name
        self.dir = os.path.join(run.out, "sessions", name)
        os.makedirs(self.dir)
        self.card = os.path.join(self.dir, "card")
        stage_card(self.card, run.contents[variant])
        self.fixture = f"{variant}:{backend.tree_digest(os.path.join(self.card, 'tandem', 'adventures'))}"
        self.expect = expect or run.backend
        compiled = run.backend == "d2" if compiled is None else compiled
        self.dev = NativeDevice(binary or run.native, self.card, self.dir, pace=run.args.pace,
                                seed=run.seed_for(name), extra_args=extra_args)
        self.twin = Twin(run.oracle, run.headless, run.contents[variant], os.path.join(self.dir, "twin"),
                         compiled=compiled, headless_check=headless_check)
        self.proxy = proxy
        self.c = None
        self.clients = []      # every power-on's client: each keeps its own unexpected boots
        self.looks = {}
        self.save_checks = []  # (boot, same, detail)
        self.save_trees = []   # (boot, native {path: bytes}, reference {path: bytes})
        self.hellos = []
        self.resets_caused = 0  # resets the suite asked for or injected on purpose
        self.close_problems = []
        self.closed = False

    def seed_saves(self, saves):
        """Puts a saves tree ({relative path: bytes}, as twin.tree gives it) on the card and in
        both references before the first boot: progress another build or card wrote."""
        if self.hellos:
            raise RuntimeError("seed_saves after the first boot")
        for root in (os.path.join(self.card, "tandem", "saves"), self.twin.snap, self.twin.headless_saves):
            for rel, data in saves.items():
                path = os.path.join(root, rel)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "wb") as f:
                    f.write(data)

    # --- power and boots ---------------------------------------------------------------------

    def on(self, once_args=(), reset_reason="poweron", timeout=20.0):
        self.c = self.dev.power_on(proxy=self.proxy, once_args=once_args, reset_reason=reset_reason)
        self.clients.append(self.c)
        hello = self.c.resync(timeout=timeout)
        self.hellos.append(hello)
        return hello

    def end_boot(self):
        """The device's boot ended (it reset or lost power): play the twin's boot and compare
        the card's save files with the references' afterwards."""
        native_saves = tree(os.path.join(self.card, "tandem", "saves"))
        self.twin.end_boot()
        if not self.twin.disabled:
            ref = self.twin.saves_tree()
            same = native_saves == ref
            detail = "" if same else f"native {sorted(native_saves)} reference {sorted(ref)}; " + ", ".join(
                f"{k}: {len(native_saves.get(k, b''))} B vs {len(ref.get(k, b''))} B"
                for k in sorted(set(native_saves) | set(ref)) if native_saves.get(k) != ref.get(k))
            self.save_checks.append((self.twin.boot, same, detail))
            self.save_trees.append((self.twin.boot, native_saves, ref))

    def unexpected_boots(self):
        """Boots no `reset` or power-on of the suite explains, over every power-on of the
        session (a power-on starts a new client, whose list starts empty)."""
        return [b for c in self.clients for b in c.unexpected_boots]

    def boot_audit(self):
        """Problems with this session's boots that only the bridge's records show (audit_boots),
        and a device that didn't answer the hello before the session closed."""
        boots, restarts = boot_records(self.dir)
        seen = [b for c in self.clients for b in c.boots_seen]
        return audit_boots(boots, restarts, self.dev.power_ons, self.resets_caused, seen) + self.close_problems

    def outside_reset(self):
        """A `reset` from someone else on the port, on purpose: the client isn't told, but the
        session counts it among the boots it caused."""
        self.resets_caused += 1
        self.dev.inject("@tandem 99999999 reset\n")

    def confirm_boot(self, timeout=5.0):
        """Before a planned power-off: a hello, which reads every line before its reply, so a
        boot the client hasn't read yet (a reboot after the last reply, an unread status
        line) shows as unexpected."""
        self.c.resync(timeout=timeout)

    def ask_reset(self, timeout=5.0):
        """Sends `reset` and returns its reply, counting it among the boots the session caused;
        the caller waits for the boot (reset does)."""
        self.resets_caused += 1
        return self.c.cmd("reset", timeout=timeout)

    def reset(self, timeout=15.0):
        """The protocol's `reset`; returns the new boot's hello."""
        r = self.ask_reset()
        if r.fields.get("delay_ms") != "300":
            raise ProtocolFault(f"reset answered {r.tail!r}")
        self.c.wait_for(r"\bev=boot\b.*\breset=sw\b", timeout=timeout)
        self.end_boot()
        hello = self.c.resync(timeout=timeout)
        self.hellos.append(hello)
        return hello

    def cycle(self, how="unplug", once_args=(), timeout=20.0, confirm=True):
        """A power cycle: the process ends (SIGKILL for an unplug), a new one starts on the card.
        confirm: a hello first (confirm_boot); off for a device that can't answer (frozen)."""
        if confirm and not self.proxy and self.dev.alive():
            self.confirm_boot()
        code = self.dev.power_off(how)
        self.end_boot()
        return code, self.on(once_args=once_args, timeout=timeout)

    def lost_power(self):
        """The device died on its own (a cut, a kill): end its boot."""
        code = self.dev.power_off("unplug")
        self.end_boot()
        return code

    def backend(self):
        """(backend, detail): the role reader this session's firmware showed, from the content
        log of every boot (backend.session_backend) and every hello's version."""
        return backend.session_backend(backend.read_content_log(self.dev.content_log),
                                       [h.get("fw", "") for h in self.hellos])

    def close(self):
        if self.closed:
            return
        self.closed = True
        if self.dev.proc is not None and self.dev.alive():
            if not self.proxy and self.c is not None:
                try:
                    self.confirm_boot()
                except ProtocolFault as e:
                    self.close_problems.append(f"no hello before the session closed: {type(e).__name__}: {e}"[:200])
            self.dev.power_off("end")
            self.end_boot()
        elif self.twin.segments or self.twin.current:
            self.end_boot()
        self.dev.close()

    # --- input and observation ---------------------------------------------------------------

    def do(self, command, timeout=30.0):
        r = self.c.cmd(command, timeout=timeout)
        self.twin.keys(command)
        return r

    def sync(self):
        return self.do("sync 20000", timeout=40.0)

    def play(self, commands):
        for command in commands:
            if command == "sync":
                self.sync()
            else:
                self.do(command)

    def navigate(self, adventure, role):
        """Library -> adventure -> role, each settled."""
        self.play([f"text {adventure}", "sync", f"text {role}", "sync"])

    def act(self):
        """The fixture's one action from a settled scene: Enter, 1 (a move, so it saves)."""
        self.play(["key enter", "text 1", "sync"])

    def leave_to_roles(self):
        """Esc, 3 (Choose another role)."""
        self.play(["key esc", "text 3", "sync"])

    def look(self, label, dump=True, mem=True):
        c = self.c
        state = c.state()
        screen = c.screen()
        frame = c.frame()
        # `frame` and `dump` hash the engine's buffer; `native` hashes what the panel shows.
        look = {"state": state, "rows": screen["rows"], "screen": screen, "frame": frame, "pixels": None,
                "native": c.native(), "mem": c.mem() if mem else None}
        if not screen["truncated"] and screen["source"] == "game":
            look["screen_hash_ok"] = text_hash(screen["rows"]) == screen["hash"]
        if dump:
            fields, w, h, pixels = c.dump()
            look["pixels"], look["w"], look["h"], look["dump"] = pixels, w, h, fields
        self.looks[label] = look
        self.twin.mark(label)
        return look

    def card_saves(self):
        return tree(os.path.join(self.card, "tandem", "saves"))

    # --- comparison --------------------------------------------------------------------------

    def compare(self, case, labels, pngs=(), observe=True):
        """Native against the reference at each label. Writes PNGs for every label in `pngs`
        and for any whose frames differ. observe=False keeps the native values out of the
        case's observations (for points that differ from run to run, such as after a kill
        timed by the wall clock); mismatches still fail."""
        if not observe:
            real = case.observe
            case.observe = lambda name, value: None
            try:
                return self.compare(case, labels, pngs)
            finally:
                case.observe = real
        if self.twin.disabled:
            return case.check(False, "no reference to compare with (the oracle and tandem-headless are required)")
        ref = self.twin.peek()
        all_ok = True
        for label in labels:
            n, r = self.looks[label], ref.get(label)
            if r is None:
                all_ok &= case.check(False, f"{label}: the reference has no such point")
                continue
            st, snap = n["state"], r["snapshot"]
            native_state = (st["screen"], "" if st["role"] == "-" else st["role"],
                            "" if st["scene"] == "-" else st["scene"], st["flags"], st["items"])
            ref_state = (snap["screen"], snap["roleId"], snap["sceneId"], sorted(snap["flags"]), sorted(snap["items"]))
            ref_rows = screen_rows(r["screenText"])
            frame_ok = n["frame"]["hash"] == r["frameHash"]
            rows_ok = n["rows"] == ref_rows
            state_ok = native_state == ref_state
            case.observe(f"{label}.frame", n["frame"]["hash"])
            case.observe(f"{label}.state", f"{st['screen']}/{native_state[1] or '-'}/{native_state[2] or '-'}"
                         f"/flags={len(st['flags'])}/items={len(st['items'])}")
            case.observe(f"{label}.screen", n["screen"]["hash"])
            all_ok &= case.check(frame_ok, f"{label}: frame {n['frame']['hash']} != reference {r['frameHash']}")
            # The game's frame, presented: `frame` must say so (presents counts every frame
            # pushed to the panel this boot; panel= says whose screen is there).
            all_ok &= case.check(n["frame"]["panel"] == "engine" and int(n["frame"]["presents"]) >= 1,
                                 f"{label}: frame reports panel={n['frame']['panel']} "
                                 f"presents={n['frame']['presents']}, not a presented game frame")
            panel = n["native"]
            all_ok &= case.check(panel["panel"] == n["frame"]["hash"] and (panel["panel_w"], panel["panel_h"]) ==
                                 (n["frame"]["w"], n["frame"]["h"]),
                                 f"{label}: the panel shows {panel['panel']} ({panel['panel_w']}x{panel['panel_h']}), "
                                 f"not the frame {n['frame']['hash']}")
            if not rows_ok:
                i = next((k for k in range(max(len(n["rows"]), len(ref_rows)))
                          if (n["rows"][k] if k < len(n["rows"]) else None) != (ref_rows[k] if k < len(ref_rows) else None)), 0)
                nr = n["rows"][i] if i < len(n["rows"]) else "(none)"
                rr = ref_rows[i] if i < len(ref_rows) else "(none)"
                case.check(False, f"{label}: screen row {i} native {nr!r} reference {rr!r}")
                case.observe(f"{label}.first_screen_difference", f"row {i}: native {nr!r} | reference {rr!r}")
                all_ok = False
            all_ok &= case.check(state_ok, f"{label}: state {native_state} != reference {ref_state}")
            if "screen_hash_ok" in n:
                all_ok &= case.check(n["screen_hash_ok"], f"{label}: screen rows don't hash to screen's hash=")
            if n["pixels"] is not None:
                all_ok &= case.check(n["dump"]["hash"] == n["frame"]["hash"],
                                     f"{label}: dump hash {n['dump']['hash']} != frame hash {n['frame']['hash']}")
            if n["pixels"] is not None and (label in pngs or not frame_ok):
                self._pngs(case, label, n, r, frame_ok)
            # The role reader so far in this boot: the expected one, or none yet (the library).
            reader = backend.classify_counts(int(panel.get("pkg_opens", 0)), int(panel.get("toml_opens", 0)))
            expect = getattr(self, "expect", None)
            if expect is not None:
                all_ok &= case.check(reader in (expect, "none"),
                                     f"{label}: this boot read roles as {reader}, expected {expect} "
                                     f"(pkg_opens={panel.get('pkg_opens')} toml_opens={panel.get('toml_opens')})")
        return all_ok

    def _pngs(self, case, label, n, r, frame_ok):
        rel_dir = os.path.join("png", self.name)
        os.makedirs(os.path.join(self.run.out, rel_dir), exist_ok=True)
        base = os.path.join(rel_dir, label.replace("/", "-"))
        w, h = n["w"], n["h"]
        pngio.write_rgb565(os.path.join(self.run.out, base + "-native.png"), w, h, n["pixels"])
        case.artifacts.append(base + "-native.png")
        if frame_ok or not r.get("png"):
            return
        rw, rh, rpix = pngio.read_rgb565(r["png"])
        pngio.write_rgb565(os.path.join(self.run.out, base + "-reference.png"), rw, rh, rpix)
        case.artifacts.append(base + "-reference.png")
        if (rw, rh) != (w, h):
            case.observe(f"{label}.size_difference", f"native {w}x{h} reference {rw}x{rh}")
            return
        count, bbox, diff_rows = pngio.diff(w, h, n["pixels"], rpix)
        with open(os.path.join(self.run.out, base + "-diff.png"), "wb") as f:
            f.write(pngio.encode_rgb(w, h, diff_rows))
        tw, th, side = pngio.side_by_side(w, h, [pngio.rgb565_rows(w, h, n["pixels"]), pngio.rgb565_rows(w, h, rpix),
                                                 diff_rows])
        with open(os.path.join(self.run.out, base + "-side.png"), "wb") as f:
            f.write(pngio.encode_rgb(tw, th, side))
        case.artifacts += [base + "-diff.png", base + "-side.png"]
        case.observe(f"{label}.pixels_differing", count)
        case.observe(f"{label}.difference_box", f"{bbox}")
        case.observe(f"{label}.reference_hash_check", fnv1a64(rpix))


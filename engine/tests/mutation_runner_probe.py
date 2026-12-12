"""Checks that a mutation runner never reuses a stale object when builds are
slow (review round 3, T3).

Runs a harness (mutation_check.py, or one that reuses its runner) with two
mutants of engine/src/game.cpp, a real one and a comment-only canary, and
sleeps before every build after the baseline, as a slow machine would. Every
build after the baseline follows a write to game.cpp (a mutant, the canary,
a restore), so each must compile game.cpp again; the probe prints PROBE: ok
when they all did. Before the runner's fix (FreshWriter, discard_objects),
a 45-second delay made the restored-tree build reuse the canary's object:
recompiled [True, True, False].

Usage (about three minutes with a 45-second delay):

    python3 -I engine/tests/mutation_runner_probe.py engine/tests/mutation_check.py <scratch-dir> 45
"""
import importlib.util
import sys
import time
from pathlib import Path

harness, scratch, delay = Path(sys.argv[1]), sys.argv[2], float(sys.argv[3])
spec = importlib.util.spec_from_file_location("h", harness)
h = importlib.util.module_from_spec(spec)
spec.loader.exec_module(h)
GAME = "engine/src/game.cpp"
h.MUTANTS = [
    ("REAL", GAME, "    if (applyAction(action, state)) {\n      persist();\n    }", "    applyAction(action, state);",
     "game never saves: must be killed"),
    ("CANARY", GAME, "// The Game facade: screens, input,", "// CANARY: the Game facade: screens, input,",
     "comment only: must survive"),
]
h.EQUIVALENT = {}
builds = [0]
real_run = h.run
compiled = []
def slow_run(cmd, cwd):
    if "--build" in cmd:
        builds[0] += 1
        if builds[0] > 1:
            time.sleep(delay)
        r = real_run(cmd + ["--", "VERBOSE=1"], cwd)
        compiled.append("game.cpp.o" in r.stdout and "-c " in r.stdout and "src/game.cpp" in r.stdout)
        return r
    return real_run(cmd, cwd)
h.run = slow_run
sys.argv = [str(harness), scratch]
code = h.main()
# Builds after the baseline follow a write to game.cpp (mutant, canary,
# restore): each must compile it again.
print("recompiled game.cpp per build after the baseline:", compiled[1:])
print("PROBE:", "ok" if all(compiled[1:]) else "STALE OBJECT REUSED")
sys.exit(code)

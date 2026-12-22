# Negative controls for native stage C

Black-box controls for `stage-c/stagec.py`: each one runs the suite with one thing broken
on purpose and checks that the suite catches it for that reason. A control that holds shows
the suite catches that fault. One that doesn't hold is a false pass, and its output is the
evidence. One that is inconclusive couldn't tell. The suite's code is used unchanged.

What "catches it" means, for the controls that inject a fault:
- the run exits 1 (0 is success; 2 and 3 are refusals, not catches);
- each target case of the fault fails or errs, and its detail contains the fault's symptom
  (for example `frame geometry` for an empty frame). Another failure, such as one the engine
  has anyway, doesn't count, and a skip, info or xfail never counts;
- each target case passes in the same selection run through the wrapper without the fault.
  If it doesn't, the control is inconclusive: on that engine it can't show anything.

The symptoms are the suite's wording when this was written. If the suite rewords them, a
control stops holding and shows the detail; it never holds by accident.

All of this is NATIVE: the firmware's test build on the virtual board. It says nothing about
the device.

| File | What it is |
|---|---|
| `native_wrapper.py` | A stand-in for `tandem-fw-native-test` (or `-d2`) that applies one fault (`EVIDENCE_FAULT`) between the suite and the real binary (`EVIDENCE_REAL`). It replaces itself with the real binary, so signals, exit codes and `reset` behave as they do without it. |
| `run_controls.py` | Runs the controls against a built tree and prints JSON (`"version": 1`). Exit 0: every control held. 1: at least one didn't hold or was inconclusive (the JSON says which). 2: usage. 3: a binary is missing. |

Both use only the Python standard library. There is no device, no network and no
installation.

## Running them

The controls need a Tandem tree with the harness merged and built: `build-fw-native/` (the
test builds and tandem-headless) and `build-stagec-oracle/`, as
[native-stage-c.md](../../../docs/research/native-stage-c.md) ("Commands") builds them. The
checkout itself will do. `revision-label` also needs a second checkout, at an earlier
revision `<rev>` whose firmware, engine or harness files differ from the tree's: `git diff
--stat <rev> -- firmware engine platform third_party` lists some. Paths are relative to
the repository root, and `<controls>` and `<controls-d2>` are new scratch folders.

```sh
cmake -S firmware/native-experiment -B build-fw-native -DCMAKE_BUILD_TYPE=Debug
cmake --build build-fw-native -j 4
cmake -S firmware/native-experiment/stage-c/oracle -B build-stagec-oracle
cmake --build build-stagec-oracle -j 4
git worktree add --detach ../tandem-other <rev>
python3 -I -B firmware/native-experiment/evidence/run_controls.py --tree . --repo-other ../tandem-other --work <controls>
python3 -I -B firmware/native-experiment/evidence/run_controls.py --backend d2 --tree . --repo-other ../tandem-other --work <controls-d2>
git worktree remove ../tandem-other
```

Expect each `run_controls.py` to exit 0 with all 14 controls held. If `../tandem-other` holds
every file the native binary was built from (a revision that differs only elsewhere),
`revision-label` is inconclusive and the command exits 1.

`--backend d2` runs the same 14 controls on the compiled-content suite (`stagec.py run
--backend d2`): the real binary behind the wrapper is `tandem-fw-native-test-d2`, the suite
gets `tandem-fw-native-test` as `--control-native`, and the cards are compiled-only. Every
control's targets are cases of the stage-c session, the to-ending session or the switch
sessions, which both suites run under the same ids. The JSON records `"backend"`.

The tree's binaries, tandem-headless included, must match their build records
(`stage-c/build_record.py`; exit 3 otherwise). The suite runs them through the wrapper, which has none, so `run_controls.py`
checks the real binaries itself and passes `--no-build-record` to the wrapped runs.

The native build needs the firmware's libraries installed (the native-experiment README,
"Build"). `--only a,b` runs some of the controls. `--repo-other` names the checkout that
`revision-label` gives the suite as `--repo`. By default it is the checkout holding
`run_controls.py`, which is the tree itself with `--tree .`: then `revision-label` is
inconclusive.

## The controls and what each one proves

| Control | Fault | Proves, when it holds |
|---|---|---|
| `wrapper-transparent` | none: the wrapper alone, and the real binary run directly | every case has the same result both ways, and the exit is the same, whatever the engine's own failures; the other controls' failures come from their faults |
| `frame-hash-flipped` | the last hex digit of every `frame` hash | a frame whose stated hash doesn't match its pixels is never a pass (target: `proto.hello-and-library`, symptom `!= frame hash`) |
| `frame-zero` | every `frame` says `w=0 h=0` | an empty frame is never a pass (`frame geometry`) |
| `screen-last-row` | the last screen row gains a character, and `screen`'s hash is recomputed to match | the screen text is compared with the oracle row by row, the last row included (`screen row`, in two cases) |
| `reboot-mid-switches` | a `reset` the suite didn't send, before C4's fifth switch | a reboot in the middle of a workload fails that workload (`switch 5:`, the switch that lands on the title screen) |
| `reboot-before-reset-stage-c` | an extra boot just before C2's own `reset` | the stage-c session counts boots (S3: `boots in the logs, the session made`) |
| `reboot-before-reset-to-ending` | an extra boot just before the to-ending endurance case's first `reset` | an extra boot that the next planned boot would hide is still seen (`boots the suite didn't cause`) |
| `session-limit-mid-loop` | `--session-limit-s 2` during 5,000 switches | a session stopped mid-loop reports its cases as errors, never as passes with a short count (`wall-clock limit`). No run without the fault: it takes minutes, and the limit is the fault |
| `cases-match-nothing` | `--cases no.such.case` | a selector that selects nothing is refused: exit 2, and no `results.json` |
| `out-reused` | old results in a non-empty `--out` | a reused folder is refused and the old results aren't touched |
| `revision-label` | `--repo` at another checkout, whose files differ from some the native binary was built from | results that name that checkout's revision say it doesn't hold the binary's sources (`"native_sources": "differ"`), naming exactly the files the control itself finds different. Inconclusive when the other checkout holds every one |
| `results-written-in-place` | an audit hook on the `open` event, which `open()` and `os.open()` both raise | `results.json` and `summary.md` are never opened with a flag that can write, create or truncate under their final names, so a crash leaves no partial file |
| `failing-run-artifacts` | reads `screen-last-row`'s output | a failing run's listed artifacts exist, and its frames are 240x135 PNGs |
| `killed-suite` | SIGKILL to the suite 1 s after its 5,000-switch session's device starts talking | no `results.json` or `summary.md` (the fixture case was finished by then, so a suite that wrote results as it went would have left some), and no device process outlives the suite by 2 s. Inconclusive if the session never started |

## Results (2026-12-21)

Setup: run_controls.py as of that day, measured on the research line before adoption, against
two built trees: the harness merged into upstream `c39daaf`, and into `d60b536`,
where `alloc.flat-10-switches` fails on the engine without any fault. Native binary sha256:
`dddd4c564e7a20f5bc484f52aa39911ba73a98ceec4ba1cf9689f9b2c29ba26d` and
`e15adf29b5b75387b290d4faf4cf2c513b628e3dc141234c06faf924cb483a23`. The host was macOS on
Darwin 25.6.0 arm64, with Python 3.15.2, Apple clang 21.0.0, CMake 4.5.1 and PlatformIO
6.2.0. Each tree's 14 controls took about 45 s. Every result below is NATIVE.

- **All 14 held on both trees, none inconclusive.** On the `d60b536` tree,
  `wrapper-transparent` holds with exit 1 both ways (the same 10 passes and one failure),
  and the frame and reboot controls hold on their own symptoms, not on that failure's exit.
- **The controls of the controls** (a scratch driver over the same `Controls` class, on the
  `d60b536` tree):
  - the right target failing for another fault's symptom (`frame geometry` expected under
    `flip-frame-hash`): does not hold;
  - the engine's own failure as the target, with no fault: inconclusive (the target fails
    without the fault);
  - a passing target with no fault: does not hold.

  The version before this change would have held on the first two.
- The judgements and the audit hook have host tests (`tests/test_run_controls.py`, run as
  the module docstring says); scratch mutants of each guard (17) were all killed.
- These controls ran the TOML backend only. Both backends since 2026-12-21: see below.

## Results on both backends (2026-12-21)

Setup: run_controls.py as of this commit, against the built tree of the commit before it
(native harness at the `d60b536` engine, before PR #32, so `alloc.flat-10-switches` fails
without any fault on both backends). `--repo-other` was a checkout at `d60b536`. The host was
macOS 26.7.3 on Darwin 25.6.0 arm64, with Python 3.15.2, Apple clang 21.0.0 and CMake 4.5.1.
Every result is NATIVE.

| Control | TOML | D2 |
|---|---|---|
| `wrapper-transparent` | holds: exit 1 both ways, 11 cases, 10 pass, none differ | holds: exit 1 both ways, 13 cases, 12 pass, none differ |
| `frame-hash-flipped` | holds (`proto.hello-and-library` fails) | holds (the same) |
| `frame-zero` | holds | holds |
| `screen-last-row` | holds (both targets) | holds (both targets) |
| `reboot-mid-switches` | holds (`stagec.c4.ten-switches`) | holds |
| `reboot-before-reset-stage-c` | holds (`stagec.s3-status-summary`) | holds |
| `reboot-before-reset-to-ending` | holds | holds |
| `session-limit-mid-loop` | holds (both targets error) | holds (both targets error) |
| `cases-match-nothing` | holds (exit 2, nothing written) | holds |
| `out-reused` | holds (exit 2, old results unchanged) | holds |
| `revision-label` | holds (the binary's sha256 recorded), under the earlier judgement, which couldn't fail (2026-12-22, below) | holds (the same) |
| `results-written-in-place` | holds | holds |
| `failing-run-artifacts` | holds (6 artifacts, 7 failing cases) | holds (the same) |
| `killed-suite` | holds | holds |

Each backend's 14 controls took under a minute (TOML 49 s, D2 48 s). Every D2 run's cases
showed backend `d2`, so the wrapper ran the D2 build. Not applicable to D2: none. The D2
suite's own cases beyond the TOML suite's (hand-overs, package faults, storage, controls)
are not targets: their negative controls are in `docs/research/native-d2.md`.

Repeated later the same day on clean builds with build records, twice: at the commit that
makes the process-kill case retry a late kill (TOML 49 s, D2 51 s), and after the protocol
checks of `frame`'s presents and panel (TOML 49 s, D2 48 s). Each time all 14 hold on both
backends, with no control inconclusive.

## `revision-label` with the source check (2026-12-22)

In the results above, `revision-label` held under its earlier judgement: results that
claimed the tree's revision, or that recorded the native binary's sha256. `stagec.py`
records that hash in every run, so the control held whatever revision the results named:
it could not fail. Now `stagec.py` compares `--repo` with the native binary's build record
(`"native_sources"`: `match`, `differ` with the files in `"native_sources_differ"`, or `not
checked`), and the control holds only when results naming another checkout say `differ`
and name exactly the recorded files that the control itself finds different.

[V, NATIVE] Setup: upstream `cf670a9` with this harness merged, built as under "Running
them"; `--repo-other` was the same merge without the fixes of that day, whose
`harness/build_record.cmake` differs from the one the native binary was built from. The
host was macOS 26.7.3 on Darwin 25.6.0 arm64, with Python 3.15.2, Apple clang 21.0.0 and
CMake 4.5.1.

- All 14 controls hold on both backends, none inconclusive. `revision-label` names the one
  file that differs.
- Negative control: the same `run_controls.py` on the tree without the fixes, whose suite
  doesn't compare `--repo`, with this tree as `--repo-other`: `revision-label` does not
  hold (exit 1; the results say nothing of the sources). The earlier judgement, on the same
  two trees, holds (exit 0), although the results name a revision the binaries weren't
  built from.
- Repeated the same day on a later merge of the harness into `cf670a9`, with the first as
  `--repo-other`: all 14 hold on both backends, and `revision-label` names the four
  harness files that differ.

## Earlier results on c39daaf (2026-12-20)

These came from the previous version of `run_controls.py`, which judged a fault caught on
any non-pass result in a run with a non-zero exit, and audited `open()` only.

Setup: an earlier version of the harness merged into `c39daaf`, measured on the research line
before adoption. The native binary's sha256 was
`649dd6e1d002781de8dc6f4c9541174b3cbb5853b038d1d47806130160d12e0f`. The host was macOS on
Darwin 25.6.0 arm64, with Python 3.15.2, Apple clang 21.0.0, CMake 4.5.1 and PlatformIO
6.2.0. All 14 controls took about 35 s in total. Every result below is NATIVE.

- **Held (11):** `wrapper-transparent`, `frame-hash-flipped`, `frame-zero`,
  `screen-last-row`, `reboot-mid-switches`, `reboot-before-reset-stage-c`,
  `session-limit-mid-loop`, `cases-match-nothing`, `out-reused`, `failing-run-artifacts`
  and `killed-suite`.
  - The device processes exit on their own when their stdin closes.
  - `cases-match-nothing` held only by accident. The run exits 1 because
    `reference.oracle-matches-headless` fails with "no boot was cross-checked", not because
    the selector is refused.
- **Did not hold (3):**
  - `reboot-before-reset-to-ending` is a false pass. The serial log shows the extra `reset`
    and its boot, yet `endurance.both-roles-to-ending` passes. The client records the boot
    as unexpected, but only the fault cases (freeze, reset twice, unexpected reset) look at
    that record. The stage-c session catches the same fault only through S3's boot count.
    The walkthroughs and the switch endurance runs have neither check.
  - `revision-label`: the results claim the revision of `--repo`, and they record each
    binary only by name and size. Results built from one revision can name another, and
    nothing in them shows it.
  - `results-written-in-place`: `results.json` and `summary.md` are written in place. A
    crash during the write leaves a partial `results.json`, which a reader could take for a
    whole one.

**Fixed since** (see "Results (2026-12-21)"). The fix, as first checked in a scratch copy of `stage-c/`, also
refuses `--cases` that match nothing with exit 2. It does four things:

- adds a check for boots the suite didn't cause to the walkthroughs and the endurance cases;
- records each binary's sha256;
- writes the results through a temporary file and a rename;
- rejects any `--cases` pattern that matches no planned case.

With the fix, `reboot-before-reset-to-ending`, `results-written-in-place` and
`cases-match-nothing` hold, and the binaries' hashes appear in the results. The fast suite
gave 37 passes and 1 info (exit 0), the deep suite gave 43 passes and 1 info (exit 0), and
stage C's 98 unit tests pass. This is an automated result about the suite, not the device.
Recording the hashes did not make `revision-label` a control that can fail: see
"`revision-label` with the source check (2026-12-22)".

## Limitations

- **The reboot is a model.** `silent-reboot` sends the protocol's `reset`, so the boot that
  follows reports `reset=sw`. A real unexpected reset (brownout, watchdog, panic) reports
  another reason, and timing that the virtual board doesn't have.
- **Fault scope.** While `silent-reboot` is armed, the wrapper forwards the suite's bytes
  line by line. It is meant for the workload sessions, not for the proxy and reset fault
  groups, which send partial lines on purpose.
- **Sensitivity to the suite's command sequence.** The controls pick their targets by
  command count (the Nth `text 2`, the Nth `reset`). If the suite's sequence changes, a
  control can land somewhere else. `wrapper-transparent` and the failing cases' details show
  where it landed.
- **`killed-suite` timing.** The kill comes 1 s after the long session's device starts
  talking. A kill during the final write is improbable at any time, which is why
  `results-written-in-place` checks the write itself.
- **Symptoms are wording.** Each fault's symptom is a phrase from the suite's own detail at
  the time of writing. A reworded suite makes the control not hold, with the detail shown.
- **Baselines.** The stage-c controls compare against one run without the fault (cached per
  selection). `session-limit-mid-loop` has none: its reason is the only check.

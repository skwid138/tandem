# Native stage C: hardware stage C's steps, unattended, on the virtual board

Can hardware stage C (role loading, switching, saving, restarting and resuming, [hardware-validation-plan.md](../hardware-validation-plan.md)) run as an unattended regression suite before any hardware session is booked? This note records such a suite, built 2026-12-20 on macOS (Apple silicon) with no device attached. It drives `tandem-fw-native-test` ([native-test-build.md](native-test-build.md)) over the test protocol (version 2, [test-build.md](test-build.md)) and compares every observation with a host reference.

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved. Every result here is **NATIVE**: the firmware's logic against a model of the board, never the device.

## Status

| State | What |
|---|---|
| Implemented | `firmware/native-experiment/stage-c/`: the suite (`stagec.py`), its protocol client, byte-level fault proxy, PNG codec, results writer, synthetic fixture, a screen oracle (`tandem-stagec-oracle`) and a mutation check. In the native harness: allocation counting in the bridge, a bridge-only `native` verb (the panel's hash and the heap counts), `--power-cut-on-save`, and a line-buffered serial log |
| Automatically validated | Registered with CTest (`native_stage_c_unit_tests`, `native_stage_c_toml`, `native_stage_c_d2`); where these run (locally, and in CI once the workflow's native job exists) is in the README, ["Tests and CI"](../../firmware/native-experiment/README.md#tests-and-ci). **At adoption** [V, NATIVE, 2026-12-22; upstream `cf670a9` with this harness merged, macOS arm64, Apple clang 21.0.0]: `ctest --test-dir build-fw-native` passes all five tests; stage C's 232 unit tests pass; fast mode gives 37 pass and 1 info on the TOML build (18.3 s) and 68 pass and 1 info on D2 (49.4 s). **History**, measured on the research line before adoption (2026-12-20): 98 unit tests pass. On this branch's engine (`d60b536`, before PR #32): fast mode 36 pass, 1 fail, 1 info in 18.4 s; deep mode 40 pass, 3 fail, 1 info in 96 s. The failures are the allocation cases, as expected before PR #32 (see Results). Mutation check: 23 of 25 suite mutants killed, 2 equivalent, 0 survived; 6 of 6 applicable deliberate faults caught, 1 not applicable. Earlier, with the suite before its review fixes and upstream `main` at `c39daaf` (PR #32 merged): fast 36 pass and 1 info, deep 42 pass and 1 info, and stage C's cases also passed at device pace (`--pace 1`) |
| Interactively tested | **Nothing.** The suite is unattended; no person has run its steps on a device |
| Hardware-validated | **Nothing.** Neither the test build nor this suite has run on a device |

Results labelled `d60b536` are the harness on the engine at `d60b536`, before PR #32, measured before adoption. This tree's engine has PR #32: its results differ where a result says so (the run at adoption is under "Status").

## What it runs

The steps follow the hardware stage C plan ([hardware-validation-plan.md](../hardware-validation-plan.md)). A physical step becomes its nearest native equivalent.

| Hardware step | Native case | How |
|---|---|---|
| C0: plug in, hello, library | `proto.hello-and-library` | A new process (`reset=poweron`), `hello proto=2`, a test build, 13 screen rows, a 240x135 frame, the library |
| C1, C2: fresh loads after a restart | `stagec.c1.r1-fresh-load`, `stagec.c2.r2-fresh-load` | `reset` (the process re-executes in place, `reset=sw`, a new boot id), library, the fixture, the role |
| C3a: three saves | `stagec.c3a.r1-three-saves` | Three "Go on" actions, each a save; both slot files exist |
| C3-unplug, C3b: power cycle, resume | `stagec.c3b.power-cycle-resume` | SIGKILL, then a new process on the same card (`reset=poweron`). The resumed state and frame equal C3a's |
| C4: ten switches | `stagec.c4.ten-switches` | Ten times Esc, 3, the other role. 11 role loads, each counted only when `state` shows the role list and then the role's scene |
| S3: status summary | `stagec.s3-status-summary` | Tandem's own `status_summary.py` over each power-on's serial log |
| C6: card integrity | `stagec.saves-match-reference` | The card's saves equal the reference's after every boot. Nothing else on the card changed |
| (none) | `alloc.flat-10-switches` | Live memory at the role list after every switch equals the reading before any role was loaded |

Outside stage C's steps:
- **Comparison:** the archivist and gardener walkthroughs with a reset in the middle (`compare.*`).
- **Faults:** the `fault.*` cases, under "Fault injection" below.
- **Oracle:** `reference.oracle-matches-headless` checks the screen oracle against tandem-headless.
- **Deep mode** adds `endurance.switches-100`, `endurance.switches-N` (default 1,000), `endurance.both-roles-to-ending` and `fault.random-kills-20`.

Two things are not mapped:
- **The physical steps:** card moves, the cable, the operator's eyes.
- **A minimum count of `ev=slow` lines** (one per role load). A slow line needs time to pass during computation, which it never does natively. Role loads are counted from `state` instead.

## How it works

**The device.**
- Each power-on is a process: `tandem-fw-native-test --serial-stdio --pace 0 --sd <card> --boot-id <distinct> --serial-log <per power-on>`.
- `--pace 0` lets virtual time run free. `sync` still waits for the reveal to finish in virtual time, so the screens are the same at any pace. At `--pace 1`, stage C's cases take 118 s instead of 2 s.
- `reset` re-executes the process in place.
- An unplug is SIGKILL. A power cut mid-save is `--power-cut-on-save N`: the process exits with code 77 at the Nth save's truncating open.

**The reference: a twin, boot by boot.** The suite feeds every key it sends to the device to a twin as well.
- At each observation point, `tandem-stagec-oracle` replays the boot so far on a copy of that boot's starting saves. It reports frame hash, screen text and state.
  - The oracle (`stage-c/oracle/screen_oracle.cpp`) is the engine's library-mode `Game` in tandem-headless's loop: ticks, keys, `takeCues`, render.
  - It exists because tandem-headless prints neither screen text nor intermediate frames.
- At each boot's end, tandem-headless (`play --library`) plays the same keys on another copy. Its final frame and saves must equal the oracle's.
- The native card's saves must equal both.

**A comparison** at a point checks:
- the frame hash;
- the 13 screen rows;
- state: screen, role, scene, flags and items;
- the screen hash, recomputed from the rows;
- that the panel shows the frame: the bridge's `native` verb hashes what M5GFX's panel holds, and it must equal `frame`'s hash and size (`frame` and `dump` hash the engine's buffer, so they can't see a frame that never reached the panel);
- when a `dump` was taken, that the decoded dump equals `frame`;
- that `frame` reports the game's frame as presented: `panel=engine` and `presents` at least 1.

Three protocol fields are checked outside the comparisons too:
- `stagec.c3a.r1-three-saves` puts its middle action in through the engine seam (`ekey enter`, `etext 1`), the other two through the keyboard controller (`key`, `text`). The reference plays the same keys either way.
- `storage.card-absent-at-power-on` requires `frame` to report `panel=adapter` on the no-card screen.
- `pending` and `sync`'s wait are not checked by any suite here (see Limitations).

Negative controls [V, NATIVE, 2026-12-21; one-line faults in a scratch copy of `test_hooks/test_main.cpp`, both fast suites]:
- the present counter never moves: 20 TOML and 43 D2 cases fail beyond `alloc.flat-10-switches` ("presents=0");
- `ekey`/`etext` events never reach the game: 4 cases fail on each suite, from `stagec.c3a.r1-three-saves` ("three actions from s000 reached s002");
- the firmware's own screen is reported as the game's (`panel=engine`): `storage.card-absent-at-power-on` fails (D2 fast; the TOML fast suite has no storage cases);
- `frame` always reports `pending=0`: nothing fails, as above.

Without a fault, both suites' results, observations and exact metrics are those of the run before these checks.

There is no comparison without a reference: `--oracle` is required.

On a difference, the suite writes `png/<session>/<point>-{native,reference,diff,side}.png` (the differing pixels in magenta) and records the first differing screen row, the differing pixel count and their bounding box.

**The client is strict.**
- Every wait has a deadline. The longest is a session's limit (900 s by default, SIGALRM), after which unfinished cases become `error`.
- A line is read from its last `[tandem] ` marker. The device escapes `[` in payloads, so anything earlier on the line is a cut or stray line, and is counted.
- Terminal fields are validated per verb.
- A dump is accepted only if:
  - its chunks are 0..n-1, once each;
  - it decodes to w x h pixels;
  - it hashes to the reported hash.
- Replies with another id are stray.
- A boot that the client didn't cause with `reset` is recorded as unexpected. Every power-on's client is kept, and at the end such a boot fails every case of its session (all sessions, for a case with several), whatever the case found, unless the case planned it (`fault.unexpected-reset` injects one and counts it itself).
- The client sees a boot only through a line it reads, so each session's boots are also checked against the bridge's own records after the run:
  - the distinct boot ids of the `ev=boot` status lines in its `serial-NN.log` files (one per power-on, and an in-place reset appends to it);
  - the `native: esp_restart()` lines in its `device-stderr.log`.

  Every power-on boots once. Every reset the session caused (asked for, or `fault.unexpected-reset`'s injected one) restarts once and boots once. Anything else fails every case of the session, a planned injection included: the session counts that one itself.

  Before a planned power-off (`close`, and a power cycle unless the device is frozen) the client sends `hello`, which reads every line before its reply. A device that doesn't answer it at close fails the session's cases.
- A scene number read from a device that isn't on a scene (a load that landed on an error screen) fails the case it happened in, with the device's screen. The session's other cases are errors that name it.
- Every case a session reports is registered before the session starts. A session that stops (any exception, the time limit, or an early return) leaves its unfinished cases as `error`, never absent; a case made outside its session's plan is an `error` too.

**Fault proxy.** In the faults session, a thread copies the device's output to the client through a seeded rule engine. Each rule fires a set number of times on lines matching a pattern:
- truncate;
- garbage lines;
- corrupt bytes;
- a stray partial line;
- duplicate;
- delay;
- drop.

The delays leave wide margins, so scheduler jitter on a loaded machine can't flip a verdict. `delay-within-timeout` delays a reply by 0.5 s and gives that call a bound 2 s longer than the delay plus `--fault-timeout`. `delay-past-timeout` delays a reply 1.5 s past the bound.

**Timing under load** [V, NATIVE, 2026-12-21]. The `fault.*` cases were run 8 at a time while release images built with `-j 4` and other tests ran (load average 10 to 17).
- **Detection.** Every detection by timeout (`freeze-*`, `unexpected-reset`, `delay-past-timeout`, `drop-terminal`) took 1.000 to 1.010 s against its 2.0 s bound. `delay-within-timeout`'s call took 0.500 to 0.510 s against 3.5 s. These margins hold as they are; `--fault-timeout` scales them all.
- **`process-death-mid-dump` was the flaky one: 1 failure in 24 runs.** Running free, the device writes its whole dump (about 29 KB, which fits in the pipe) in a few milliseconds. On a loaded host, the SIGKILL sent on seeing the first chunk can arrive after the dump has finished. The terminal line then reached the client, and the case failed with "the dump completed after the kill", though nothing had gone wrong.
- **The fix.** A kill that lands after the dump has finished tests nothing, so the attempt is repeated on a new boot, at most three times in all. The case is an `error` if no kill lands mid-dump; it is never a pass. A retried pass records `attempts`.
  - After the fix: 32 runs under the same load, all pass; one needed a second attempt.
  - Negative control: with the kill delayed 0.5 s after the first chunk, the case is an `error` ("each of 3 kills landed after the dump had completed"). Before the fix it was a `fail`.
- **A recovery that stalled once, so the proxy session stopped.** It happened in one run at load 10 to 17, beside a `-j 4` mutation check.
  - `delay-past-timeout` detected its timeout in 1.0003 s. The resync after it then got no reply within its 6 s (`--fault-timeout` + 5): the client's transcript shows nothing at all in that time, though the device's serial log has the reply.
  - The session stopped, so that case and the three after it (`drop-terminal`, `cut-command`, `stale-cut-command`) were errors ("no complete line before the deadline"). They failed closed.
  - It did not happen again in 5 later runs at load 3 to 7. In 133 earlier proxy sessions, 8 at a time under load included, that resync's reply took 1.49 to 1.51 s (the rest of the 2.5 s delay).
  - The cause wasn't found [?]. A stall of several seconds in the client's process or its proxy thread fits what was seen.
- **Headroom.** A reply that nothing times now gets `--fault-timeout` + 20 s (`REPLY_HEADROOM_S` in `stagec.py`). That covers the resync after each wire fault, and `stale-cut-command`'s `state`, which had `--fault-timeout` alone. Detection bounds are unchanged.
  - Reproduction: an 8 s stall injected into `delay-past-timeout`'s delivery gives the same four errors with the old 6 s. Now it passes.
  - Still caught, only later. A resync that sends no line end first fails `cut-command` after 21 s ("no recovery after a cut command"). A firmware whose framer never drops a stale line fails `stale-cut-command` after 21.8 s. S12 (no resync after a wire fault) is still killed by `cut-command`, and S6 and S11 by the unit tests.
  - The cost: a reply that is really lost takes 21 s to report, where it took 6 s (1 s for `stale-cut-command`).
  - So a stall under 21 s passes, and only its latency shows it. Each proxy case records its recovery resync's latency as `recover_s`, and `stale-cut-command` records its `state` reply as `call_s`, in the case's metrics in `results.json`. Normally `recover_s` is about 0.1 ms, 1.5 s for `delay-past-timeout` (the rest of its delay) and 0.5 s for `cut-command` (the thaw). The injected 8 s stall shows as 8.0 s. Like the other timings, they are recorded, not gated: no case fails on them.
  - A CI risk remains: a stall over 21 s would still give these errors.

**The `native` verb [V, NATIVE].** `@tandem <id> native` is answered by `tandem-fw-native-test`'s bridge and never reaches the firmware; the device has no such verb, and the firmware's protocol is unchanged:

```
[tandem] test <id> ok native panel=<hex16> panel_w=240 panel_h=135 live_n=<n> live_b=<n> allocs=<n> heap_total=<n> heap_free=<n> pkg_opens=<n> toml_opens=<n> adv_opens=<n> card=<out|in|mounted>
```

- `panel=`: the protocol's frame hash (FNV-1a 64, each pixel's low byte first) over the panel, read back from M5GFX at rotation 0.
- **Live allocations:** the bridge counts operator new/delete during `setup()` and the test build's loop (before that change it counted nothing, and `mem` reported `heap_free == heap_total`). `live_n`, `live_b` and `allocs` are the board's counts.
- `pkg_opens=`, `toml_opens=`, `adv_opens=`: this boot's opens for reading of role packages, role TOML and `adventure.toml` on the virtual card. Every compared point checks that the boot read roles the way the suite's backend does, and every case records a `backend` observation: [native-d2.md](native-d2.md).
- `card=`: `out`, `in` (not mounted, or a stale mount from before a pull) or `mounted`.
- **Board actions.** `@tandem <id> native <action>` changes the virtual board, then answers as above. The actions are `card-out`, `card-in`, `content-read-errors <n>` (the next n reads of any content file fail with EIO), `role-read-errors <n>` (the same, role files only: packages or role TOML, so a load fails after `adventure.toml`), `save-write-errors <n>` and `save-read-errors <n>`. An unknown or malformed action answers `err native bad-action` and changes nothing. A line the bridge doesn't take (upper case, or an action over 40 characters) goes on to the firmware, which answers `err` (`bridge.native-actions`). The storage and package fault cases use these actions: [native-d2.md](native-d2.md).
- The allocation cases require them: a bridge without the verb answers `err`, which ends the session with its cases as `error`. They are never skipped.
- The bridge holds a line that starts like `@tandem <id> native` (the id 1 to 8 digits, as the firmware takes it) only until a byte rules it out or the read that brought it ends; then the bytes go on to the firmware unchanged, before the next loop pass. So every other command, a cut one included, reaches the firmware as and when the host sent it, and the firmware's 500 ms stale-line rule sees the same gaps (`fault.input.stale-cut-command`). A `native` line split across two reads goes on to the firmware, which answers `err`.
- An earlier version appended the counts to `mem`'s reply, within its 256 bytes. That left 20 bytes of headroom, and the counts vanished silently (the case became `skip`) once the firmware's line grew.

**Random kills.** The kills start after one acknowledged save, so every tear must leave a good record to resume from. Only the suite's own SIGKILL may end a boot: a link that fails before the kill, or an exit other than -9, fails the case. A save file that differs from the reference is torn only if it is the slot the interrupted save was writing (it differs between the reference and the reference after one more action) and holds a strict prefix of that record, empty included. A torn slot that no save has rewritten since (resuming doesn't save) is the same tear in the next boot. Anything else is a difference and fails.

**Results.**
- Each run writes `results.json` in the shared results format (version 1), `summary.md`, PNGs and per-session transcripts and serial logs. Both documents are serialised first, then written through a temporary file and a rename, `results.json` last, so neither is ever partial.
- `toolchain` records each binary's name, size and SHA-256 (`native`, `headless`, `oracle`, `control_native`), and `build_record`: `matched`, or `not checked` under `--no-build-record`. `revision` names only the checkout the run was pointed at with `--repo`; the hashes tie the results to the binaries that ran. They are not observations, so a rebuild doesn't show as a changed result.
- A `--cases` pattern that matches no case of the chosen mode and backend is a usage error (exit 2), before anything runs.
- Results that depend on kill timing (which slot survived) are metrics, never observations, so observations stay comparable across runs.
- The suite never updates an expected result.

**Build records.** A binary built from sources the tree no longer holds is refused, never run (exit 3, nothing written).
- **Why.** make and ninja rebuild by modification time. A source put back with an older time doesn't make them rebuild: `mv` of a saved copy, `cp -p`, `tar -x`. The binary built from the changed file stays, and passes for a new build. GNU Make 3.81, as shipped with macOS, also compares times only to the second.
- **The record.** After every link, the build writes `<binary>.sources` next to the binary (`harness/build_record.cmake`, a POST_BUILD step). It holds the binary's SHA-256 and the SHA-256 of every source file as built. It covers `tandem-fw-native`, `tandem-fw-native-test` and their `-d2` twins, the oracle, and the `tandem-headless` the native tree builds (`build-fw-native/platform_headless/`).
  - Each native binary's record covers `FW_SRC_DIR` (test hooks included), `engine/include`, `engine/src`, `platform/host`, `third_party` and the harness's `board/`, `fakes/` and `harness/`, with both `CMakeLists.txt` files; and the libraries: `firmware/cardputer/platformio.ini`, which pins them, each library's install metadata (`library.json`, `library.properties`, `.piopm`) and M5Cardputer's sources (its key table). The record names the library files `installed`: checked as every source is, but when `-DM5_LIBDEPS_DIR` puts them outside the tree, comparing the binary's sources with a checkout (`--repo`) leaves them out of the tree's root and takes each where it is.
  - The oracle's record covers its own folder, the engine, `platform/host` and `third_party`, and, when the native tree builds it, the native tree's `CMakeLists.txt`, whose compile options it also takes. Built on its own (`build-stagec-oracle/`) or by the native tree, it compiles with `-funsigned-char`, as the device's compiler treats `char`.
  - tandem-headless's record covers the engine, `platform/host` (the package compiler), `platform/headless` and `third_party`, with the CMake files that configure them. Upstream's `platform/headless/CMakeLists.txt` defines the target, and CMake attaches a post-link step only in the folder that created a target. So the record is written by `tandem-headless-build-record`, a target of the native tree that builds after the headless on every build of the folder. Building the headless alone (`--target tandem-headless`) leaves the old record, which names the old binary: it is refused until the folder is built.
  - Every recorded file is also a link dependency (`LINK_DEPENDS`). An edit anywhere relinks every binary and rewrites its record. A new file reconfigures the build first (`CONFIGURE_DEPENDS`).
  - **What was compiled, not what is there.** A relink doesn't compile every changed file again, and a build needn't link a recorded binary at all: a build of one target (`--target tandem-headless`), of a library, or one that fails or is stopped compiles files into objects that a later build links. So the record says what each file was when it was compiled, and the build folder's state (`tandem-build-state/`) carries that from build to build: one entry per recorded file, a hash and a time.
    - **The stamp.** Every build of the folder, whatever its target, first runs `tandem-build-stamp`: every library and executable of the folder depends on it (set up once the top-level `CMakeLists.txt` is done), so it runs before anything is compiled. It takes each recorded file into the state. Unchanged since its entry: kept. Changed, and newer (in whole seconds, as make compares) than its entry and than every object of the folder's targets: taken, since make will compile it before anything links it. Changed without that: not known. make may never compile it (put back with an older time), or compiled it before it was put back.
    - **The record**, after each link, names each file as the state has it. A file changed since this build's stamp, while the build ran, is not known either: its compile may have come before the change or after.
    - A file not known is named in the record by a hash no file has. The build warns, and the runners refuse the binary ("source(s) not known as built"). Touching the file clears it: the next build compiles it and takes it. So does a clean build, which deletes the records and the state (`ADDITIONAL_CLEAN_FILES`). A folder with no state takes every file as it is.
    - It fails closed. A file compiled separately per target (the firmware sources, the test hooks) can be refused although this binary's own object is right, and a file changed during a build is refused whether or not its compile saw the change.
- **The check.** `stage-c/build_record.py` refuses a binary in three cases: it has no record, its own hash isn't the recorded one, or a recorded source's hash has changed. The remedy is `cmake --build <folder> --clean-first`, or touching the changed files and building again.
  - `stagec.py` checks `--native`, `--control-native`, `--oracle` and `--headless`.
  - `run-experiment.sh` checks `--native`, `--headless` and `--prefix-native`.
  - `mutation_check.py` and `evidence/run_controls.py` check the real binaries themselves, tandem-headless included, then pass their wrappers with `--no-build-record`. That option is the only way to run an unrecorded binary. The results then say `"build_record": "not checked"`, `summary.md` says so in its own line, and the runner says so on stderr.
  - A tandem-headless built by upstream's own CMake (`build/platform/headless/tandem-headless`) has no record, so it is refused: use the native tree's. Nothing can vouch for an unrecorded binary, and accepting one is the false pass below.
- **Why tandem-headless too** [V, NATIVE, 2026-12-21, a scratch copy of the harness merged onto upstream `cf670a9`]. It makes the scenario references and the twin's frames, and it compiles the cards: the D2 cards, and the full-size fixtures in both backends (`fullsize.fixture`). A headless linked before a change to the package compiler stages cards the tree's own compiler can't make.
  1. Build everything. Change `platform/host/package_writer.cpp` so that every pool string is NUL-terminated (the compiler's own read-back then refuses every package: "the package index is damaged").
  2. Rebuild the firmware binaries and the oracle, not the headless. Their records match.
  3. Stage C exits 0 with the old headless in both backends (68 passes in `d2`, 37 in `toml`). Rebuilding the headless, both exit 1: the tree can't compile a single card.
  4. The same with the file arriving with an old time (`cp -p`): every folder built normally compiles nothing; the firmware and oracle records refuse; after their `--clean-first`, the standalone headless still compiled nothing and stage C d2 exits 0 again.
  5. With the headless's record, every runner refuses at steps 3 and 4 (exit 3, naming `tandem-headless` and `package_writer.cpp`), the standalone headless always (no record). Once the native folder is built, or cleaned, the suites fail for real (exit 1). With `--no-build-record`, step 3 still exits 0, now labelled as unchecked.
  6. `stage-c/tests/test_build_record.py` repeats both ways on a small CMake project whose tool is defined in a subdirectory (`TargetDefinedElsewhere`), and `stage-c/tests/test_headless_record.py` checks each runner's refusal of an unrecorded or stale headless.
  - The other direction: an engine change (the title text one pixel lower) with a stale headless fails the scenarios (15 fail) and `reference.oracle-matches-headless`. That is a false fail, not a pass: the references disagree with a firmware that is right.
- **Not covered:**
  - An edit inside an installed library other than M5Cardputer's sources that leaves the library's install metadata as it was. Compiler and SDK headers.
  - A file changed and changed back within one build. Two builds of the same folder at once.
  - A new file that shadows a recorded header without any recorded file changing.
  - A build folder whose objects were already stale when its first stamp ran, or whose state was removed, or whose objects or state entries were given older times, by hand.
  - The rules were tested with Unix Makefiles only. Ninja also goes by times and orders a target's compiles after the custom targets it depends on, so they should hold there [I].
- **Negative control** [V, NATIVE, 2026-12-21; a scratch copy of the tree, built with this CMake].
  1. Keep `sd_storage.cpp` with `cp -p`, mutate it (D-SAVE-NOTHING) and build. The build relinks, and the record matches the mutant.
  2. Put the original back with `mv`, which restores its old time, and build again. Nothing relinks: the test binary's SHA-256 is still the mutant's.
  3. `build_record.py`, `stagec.py` and `run-experiment.sh` each exit 3, naming `sd_storage.cpp`, and none writes its `--out`.
  4. After `--clean-first`, the check passes.
  5. The same slip, then an unrelated line in `engine/src/rules.cpp` and a build: both binaries relink, `sd_storage.cpp` is not compiled, and the build warns. The check still refuses, naming `sd_storage.cpp`. Before the rule above, the relink rewrote the record from the files as they were, and the check passed a binary built from the mutant. After touching `sd_storage.cpp`, the next build compiles it and the check passes.

  6. The shared-library case. Keep `engine/src/rules.cpp` with `cp -p`, mutate it, and build only `tandem-fw-native-test` (the per-target command under "Commands"). Put the original back with `mv`, then run a full build. The other three binaries relink against the library holding the mutant, and `rules.cpp` is not compiled. Before the folder state, `tandem-fw-native`, `tandem-fw-native-d2` and `tandem-fw-native-test-d2` held the mutant yet passed the check (exit 0). Now all four are refused, naming `rules.cpp`, and the build warns. Touching the file, or `--clean-first`, makes all four pass again.

  7. A build that records nothing [V, NATIVE, 2026-12-22; upstream `cf670a9` with this harness merged, before and after the stamp]. Build the folder. Touch `engine/src/rules.cpp` (unchanged) and build `--target tandem-headless` alone: it compiles the file into the engine library and writes no record. Put D-SAVE-STALE-SCENE's edit into the file with a time one second after the last record, which is before that compile. Build the folder: make compiles nothing, and every binary relinks. Before the stamp, every record took the edited file's hash, `build_record.py` exited 0 for `tandem-fw-native` and `tandem-headless`, and `ctest` passed all five tests on binaries without the edit. With the stamp, the build warns, `build_record.py` exits 3 for both ("1 source(s) not known as built", naming `rules.cpp`), and every suite refuses its binaries. Touching the file, the build compiles it, and the scenarios fail as they should (`card-pull`, `power-cut`), with stage C on both builds. Stage C's unit tests fail too, since the tree has lost the text of D-SAVE-STALE-SCENE's fault (see "Commands", the mutation check).

  `tests/test_build_record.py` repeats step 5 on a two-file C project, for a source and for a header, and fails without the rule. It repeats step 6 on two binaries sharing one static library (`SharedLibrary`), which failed before the folder state, and the state's rule directly, including the same whole second. Step 7 is repeated after a build of the library alone, after a build that failed before linking, with a time from inside such a build (its compile 5 s after its start), and after a build of a tool defined in a subdirectory alone (`TargetDefinedElsewhere`); all four failed before the stamp. So did a fifth: a file put back with a time after its own object but before a later compile of another file is compiled again (make compares it with its own object), and then put back as it was, it isn't. The kept hash then matched the file while the binary held the other content; a file not known stays refused until touched. Direct tests of the script cover a file changed while the build ran, configure's own objects (which don't count), and a record written without the stamp (nothing vouched for).

  Normal edits pass too. An appended line in a test hook relinks both binaries, `tandem-fw-native` included, which doesn't compile it. So does a line in `engine/src/rules.cpp`, and a new header after the reconfigure. A Debug binary's SHA-256 differs between clean builds of the same sources on macOS (the debug map holds the objects' times [I]). That is why the record names the binary that was actually linked.
- **Guard mutants** [V, HOST, 2026-12-21]. Each of the check's and the wiring's predicates was broken in turn in a scratch copy, 16 mutants in all: the binary hash, the source hashes, a missing record, a gone source, the header, a record with no sources, the exit code, later binaries, the record script's binary and source lines, and each runner's call. 13 were killed by the unit tests at once. Three survived: the header, a record with no sources, and `mutation_check.py`'s own check. Each was closed with a test (`test_build_record.py`), which now kills it. Four more break the relink rule: a file not compiled again recorded as it is now, the same second counted as newer, the previous record ignored, and a clean build keeping the old record. The unit tests kill all four, and the 16 others still.
  - Five more break the folder state, and the unit tests kill each: the state not consulted, the same second counted as newer, the state never written, the state kept by a clean build, and the state taking a file as it is rather than as judged.
  - A sixth makes the binaries share one temporary name for the state's entries. No unit test kills it, since they build serially. On the harness at `-j 4`, it failed 1 of 7 parallel builds: a rename lost the race, so the build failed and make deleted that binary. With a temporary name per binary, none of 10 parallel builds that linked all four binaries failed. Since the stamp, only the stamp writes the state, before anything is compiled, and the records only read it.
  - Since the stamp [V, HOST, 2026-12-22], 13 more break it, and the unit tests kill each: the targets' dependency on the stamp dropped, the stamp never set up, libraries or subdirectories left out of it, the objects' time ignored, the entry's time ignored, a file not known keeping its old hash, the record taking a file changed during the build, a record taking a file with no entry, the same second counted as newer, configure's objects counted, the stamp taking every change, and the check not naming a file not known. So do 7 of the `--repo` comparison (each file counted as held, the status always `match`, or computed with the records unchecked, the summary's `differ` line dropped, and the control's judgement ignoring the claimed revision, the status, or which files are named), 4 of the fault check (every fault optional, a fault found twice accepted, the check not exiting, or never run) and 1 of the write audit (only `results.json` logged). The scratch copy, unmutated, passes.

## Commands

These commands are zsh-safe.
- Run them from the root of a Tandem checkout (or worktree).
- PlatformIO's libraries must already be installed into that checkout's own `firmware/cardputer/.pio/libdeps` (`pio pkg install -e cardputer` in `firmware/cardputer`). Never share them between worktrees.
- `out/`, `build/` and `build-*/` are ignored by Git.
- The native harness needs SDL2's development files (M5GFX's SDL panel). The root configure also builds the SDL2 simulator by default; `-DTANDEM_BUILD_SIMULATOR=OFF` skips only the simulator.

```sh
cmake -S firmware/native-experiment -B build-fw-native -DCMAKE_BUILD_TYPE=Debug
cmake --build build-fw-native -j 8
cmake -S firmware/native-experiment/stage-c/oracle -B build-stagec-oracle
cmake --build build-stagec-oracle -j 8
python3 -B -m unittest discover -s firmware/native-experiment/stage-c/tests -t firmware/native-experiment/stage-c/tests
python3 -B firmware/native-experiment/stage-c/stagec.py run --native build-fw-native/tandem-fw-native-test --headless build-fw-native/platform_headless/tandem-headless --oracle build-stagec-oracle/tandem-stagec-oracle --content content --out "$PWD/out/stagec-fast"
```

For the compiled-content build (D2), add `--backend d2 --control-native build-fw-native/tandem-fw-native-test` with `--native build-fw-native/tandem-fw-native-test-d2`: [native-d2.md](native-d2.md).

For deep mode, add `--mode deep` (and `--deep-switches N`) and give a new `--out`. To run only stage C's cases at device pace, add `--pace 1 --cases 'stagec.*'`. On a laptop, prefix long runs with `caffeinate -i`: macOS's monotonic clock stops during sleep, so a run's own durations leave sleep out, but its wall time doesn't.

The mutation check needs a new `--work` folder, and runs for about 13 minutes (it builds a faulty copy per applicable fault):

```sh
python3 -B firmware/native-experiment/stage-c/mutation_check.py --native build-fw-native/tandem-fw-native-test --headless build-fw-native/platform_headless/tandem-headless --oracle build-stagec-oracle/tandem-stagec-oracle --content content --work "$PWD/out/stagec-mutation"
```

Before it builds anything, it checks each deliberate fault's text against the committed file the fault edits, and exits 2 naming every one that isn't there exactly once. None may be absent: the engine has had D-ENG-H2's code since PR #32, so a tree without it has drifted. `stage-c/tests/test_mutation_check.py` checks the same against the tree, and CTest's `native_stage_c_unit_tests` runs it, so an upstream edit to a faulted firmware or engine line fails there first, not minutes into an on-demand run.

## Results (2026-12-20, NATIVE)

Two engines, two suite versions:
- **`d60b536`:** engine and firmware at `d60b536`, before PR #32 ("free what was made for a role when the player leaves it"), and the suite with its review fixes (under "Findings", 7). Run on a clean tree.
- **Earlier:** upstream `main` at `c39daaf` (PR #32 merged) and the suite before its review fixes, on a branch outside this history (so no commit is cited). Those runs are summarized where they differ; the fixes found no case whose result they changed on a correct build (finding 7).

**Fast mode, `d60b536`: 38 cases, 36 pass, 1 fail, 1 info, 18.4 s [V, NATIVE].** Wall seconds per case are below. A session's start-up and shared steps are counted in its first case. Earlier (`c39daaf`): 36 pass and 1 info in 17.5 s, `alloc.flat-10-switches` passing.

| Case | Result | s |
|---|---|---|
| `env.fixture` | pass | 0.00 |
| `proto.hello-and-library` | pass | 0.12 |
| `stagec.c1.r1-fresh-load`, `stagec.c2.r2-fresh-load` | pass | 0.21, 0.21 |
| `stagec.c3a.r1-three-saves` | pass | 0.36 |
| `stagec.c3b.power-cycle-resume` | pass | 0.22 |
| `stagec.c4.ten-switches` | pass | 0.80 |
| `alloc.flat-10-switches` | **fail**, expected before PR #32: leaving a role kept 2 blocks, 103 or 104 B | 0.00 |
| `stagec.saves-match-reference` (with C6) | pass | 0.00 |
| `stagec.s3-status-summary` | pass | 0.03 |
| `compare.archivist-walkthrough`, `compare.gardener-walkthrough` | pass | 0.53, 0.46 |
| `fault.power-cut-first-save`, `fault.power-cut-third-save` | pass | 0.48, 0.56 |
| `fault.freeze-then-thaw`, `fault.freeze-unresponsive` | pass | 1.26, 2.44 |
| `fault.proxy.` truncate-terminal, truncate-dump-chunk, garbage-lines, corrupt-dump-chunk, stray-partial-line, duplicate-terminal, duplicate-dump-chunk | pass | 0.00 to 0.01 |
| `fault.proxy.delay-within-timeout`, `delay-past-timeout`, `drop-terminal` | pass | 0.50, 2.50, 1.00 |
| `fault.proxy.corrupt-terminal-value` | **info** (by design: see finding 4) | 0.00 |
| `fault.input.cut-command` | pass | 0.50 |
| `fault.input.stale-cut-command` | pass | 0.80 |
| `fault.reset-mid-reveal-after-save`, `reset-in-menu`, `reset-at-role-list`, `reset-twice-quickly` | pass | 0.43 to 0.52 |
| `fault.unexpected-reset` | pass | 1.34 |
| `fault.process-death-idle`, `fault.process-death-mid-dump` | pass | 0.43, 0.43 |
| `fault.random-kills-3` | pass | 1.03 |
| `reference.oracle-matches-headless` | pass | 0.00 |

**Deep mode, `d60b536`: 44 cases, 40 pass, 3 fail (`alloc.flat-10-switches`, `alloc.flat-switches-100`, `alloc.flat-switches-1000`), 1 info, 96 s [V, NATIVE].** It runs the fast cases plus:
- `endurance.switches-100`: 5.4 s, 50 ms per switch, 101 role loads seen, pass.
- `endurance.switches-1000`: 53.8 s, 52 ms per switch, 1,001 role loads seen, pass.
- `alloc.flat-switches-100`: fail, 104 B kept at the role list at most (before any role: 13 blocks, 69,184 B).
- `alloc.flat-switches-1000`: fail, 104 B kept at the role list at most (before any role: 13 blocks, 69,184 B).
- `endurance.both-roles-to-ending`: 10 s, pass. r1 to its ending and r2 likewise, one save per scene, with a power cycle every 7 actions and a `reset` every 5; every resume compared with the reference, saves included.
- `fault.random-kills-20`: 4.7 s, pass. 20 kills: 15 resumed at the newest save, 5 at the last acknowledged one, 0 torn slots.

Earlier (`c39daaf`), deep mode gave 42 pass and 1 info in 95 s: 1,001 role loads at 51 ms per switch, the allocation cases passing, and `fault.random-kills-20` resuming 14 times at the newest save and 6 at the last acknowledged one. At `--pace 1` (device speed), stage C's ten cases passed in 118 s.

**Endurance and allocations [V, NATIVE].**
- At the role list, live memory is 13 blocks and 69,184 B before any role is loaded.
- With PR #32 (`c39daaf`), it was the same after every one of 10, 100 and 1,000 switches: spread 0, growth 0 B per switch.
- Before PR #32 (`d60b536`), the role list after leaving a role holds 15 blocks: 69,288 B after leaving r1 and 69,287 B after leaving r2, so 2 blocks and 103 or 104 B are kept. The figure doesn't grow with more switches (it alternates by role). The three allocation cases fail on that kept memory, for exactly this reason.
- r1 and r2 each load to the same live figures every time.
- The board's `live_b` always equals `mem`'s `heap_total - heap_free` (both are the native model's figures: an internal consistency check).
- This is evidence, in the native model, for PR #32's claim that leaving a role keeps nothing made for it, and that the engine before it kept a little. It is not evidence about the ESP32-S3's heap or fragmentation [HW].

**Fault injection [V, NATIVE].** Every fault had a bounded wait and a verdict. None hung.

| Fault | Outcome |
|---|---|
| Power cut at a save's truncating open (`--power-cut-on-save`) | The first save: no good record yet, so the documented "could not be read" notice, then a fresh start. The third save: resumed at the second save |
| SIGSTOP then SIGCONT | A Timeout within its bound, then resync and the same state |
| SIGSTOP for good | A Timeout within its bound, then a resync that also times out (verdict: unresponsive). A power cycle then resumes at the last save |
| Truncated terminal or dump chunk; corrupted dump chunk; duplicated dump chunk | MalformedReply, then resync. The dump after recovery equals the clean one |
| Garbage lines, a stray partial line, a duplicated terminal, a delay within the timeout | Tolerated. The answer equals the clean one |
| A delay past the timeout; a dropped terminal | Timeout within its bound, then resync. The state equals the clean one |
| A well-formed corrupted value | Accepted by the client (info). Only a comparison can see it |
| A command write cut mid-line | Resync's line end closes it (`err fra unknown-verb`). The next answers are correct |
| A command write cut right after its id, then a pause past 500 ms | The device drops the stale line by itself; the next command is answered with no resync |
| `reset` mid-reveal after a save, in the menu, at the role list, twice quickly | A new boot (`reset=sw`), then resume at the last save, equal to the reference |
| A reset the client didn't ask for | Flagged as an unexpected boot, then resync and resume |
| SIGKILL idle, mid-dump, and at random while actions stream | A fresh power-on resumes at the newest or the acknowledged save, never at nothing. Under load (8 runs at a time), 640 kills tore 6 slots (0 B), each the slot being written; every resume used the other slot. An earlier count of 2 tears in 3 kills used a looser rule, which counts a last tear again in the closing boot, so it may have been one tear [I] |
| The device dying by itself while kills stream (a power cut at a save, through a wrapper) | Fails `fault.random-kills-3`: the link failed before the suite's kill, and the exit is 77, not -9 |

**Mutation check [V, NATIVE]** (`mutation_check.py`, 752 s on `d60b536`; every mutant and fault in a scratch copy). The correct build already fails `alloc.flat-10-switches`, so a fault counts as caught by the cases it fails beyond those.

Repeated on 2026-12-21 after the build records, the protocol checks and the process-kill retry: the same verdicts for every fault and mutant, in 808 s. Two defects of the check itself were fixed first. S17's text had matched two places since `freed_case` was added, so the check stopped at S17. And the build records' tests, which need the harness's CMake script, failed in every mutant's copy, so every suite mutant counted as killed by the unit tests. `mutation_check.py` now refuses a suite mutant whose text isn't in the suite exactly once before anything runs, and the tests that can't run in a copy are left out there (`tests/test_mutation_check.py`).

Deliberate faults: 6 of 6 applicable caught.

| Fault | What | Caught by (beyond the baseline) |
|---|---|---|
| D-SAVE-NOTHING | firmware: a save reports success and writes nothing | 18 cases: `compare.archivist-walkthrough`, `compare.gardener-walkthrough`, `fault.freeze-then-thaw`, `fault.freeze-unresponsive` and 14 more |
| D-SAVE-SHORT | firmware: a save drops its last byte | 18 cases: `compare.archivist-walkthrough`, `compare.gardener-walkthrough`, `fault.freeze-then-thaw`, `fault.freeze-unresponsive` and 14 more |
| D-SAVE-STALE-SCENE | engine: a save records the role's first scene, not the current one (well formed: the read-back passes) | 18 cases: `compare.archivist-walkthrough`, `compare.gardener-walkthrough`, `fault.freeze-then-thaw`, `fault.freeze-unresponsive` and 14 more |
| D-SAVE-STALE-SCENE-SHARED | the same engine fault in the native build, the oracle and tandem-headless (the twin shares it) | 5 cases: `fault.power-cut-first-save`, `fault.power-cut-third-save`, `fault.random-kills-3`, `stagec.c3a.r1-three-saves` and 1 more |
| D-NO-PUSH | firmware: the frame never reaches the panel (frame and dump hash the engine's buffer) | 20 cases: `compare.archivist-walkthrough`, `compare.gardener-walkthrough`, `fault.freeze-then-thaw`, `fault.freeze-unresponsive` and 16 more |
| D-SELF-CUT | the random-kills session's second boot dies by itself at its first save (exit 77) | 1 case: `fault.random-kills-3` |
| D-ENG-H2 | engine: leaving a role keeps what its save slots hold of it (PR #32's H2) | not applicable: its code isn't in `d60b536`'s engine/src/game.cpp (the check now refuses a tree without it) |

Suite mutants: 25 in all, 23 killed, 2 equivalent, 0 survived.

- **Killed by the unit tests (20):** S1 (compare ignores a frame mismatch); S2 (compare ignores a screen text mismatch); S3 (compare ignores a state mismatch); S4 (a dump's pixels need not hash to its hash); S5 (a dump chunk may arrive twice); S6 (a read swallows its timeout); S7 (a line is read whole, not from its last marker); S8 (terminal lines aren't validated); S9 (an unexpected boot isn't recorded); S11 (an undetected fault passes); S15 (a role's leftovers at the role list pass: PR #32's claim unchecked); S16 (compare ignores what the panel shows); S17 (missing allocation counts are a skip); S18 (a session's unfinished cases aren't settled); S19 (only a timeout settles a session's cases); S21 (any shorter save file counts as torn); S22 (a role load counts without `state` showing it); S23 (a switch need not reach the role list); S24 (the oracle is optional); S25 (compare without a reference passes).
- **Killed by the fast run (1):** S12 (no resync after a wire fault).
- **Killed by a fault build (2):** S13 (the card's saves aren't compared, by D-SAVE-NOTHING); S20 (random kills accept a device that died on its own, by D-SELF-CUT).
- **Equivalent, S10:** Flatness at the role list is implied by the before-any-role baseline check (S15's guard): the baseline is required (without it the allocation case is an error), and every role-list reading must equal it, so readings that vary already fail that check. The flatness check stays for its own message.
- **Equivalent, S14:** C3b's resumed state can differ from C3a's only in scene, flags or items. At C3b's point (r1 at s003) the fixture's role holds no flags (the first is set by s005's action) and the fixture has no items, and a different scene is a different screen: C3b's own frame check (resumed frame = frame at the save) and the twin comparison see it. The guard matters for state that doesn't show; endurance.both-roles-to-ending covers flags across resumes.

## Findings

No defect in Tandem's firmware or engine was found (the allocation failures on `d60b536` are the behaviour PR #32 changed). The findings are about the harness, the protocol and this suite.

1. **Harness: the bridge counted no allocations (fixed) [V, NATIVE].**
   - What: `tandem-fw-native-test` never set `board.heap.accounting`, so every `mem` reply and status line reported `heap_free == heap_total` (300 KiB free) whatever the firmware held.
   - Fix: the bridge now counts during `setup()` and the test build's loop, as `run.cpp` counts the game build.
   - Reproduction before the fix: build `tandem-fw-native-test`, send `@tandem 1 mem` after loading a role; `heap_free` equals `heap_total`.
2. **Harness: the serial log lost its tail on SIGKILL (fixed) [V, NATIVE].**
   - What: `--serial-log` was fully buffered, so a kill (the suite's unplug) dropped up to a buffer's worth of lines and left a cut status line. `status_summary.py` then reported "1 status line(s) could not be parsed", a problem a device's serial monitor would not have recorded.
   - Fix: the log is now line-buffered.
   - Reproduction before the fix: `stagec.s3-status-summary` fails with `unparsed=1`, and the first power-on's serial log ends mid-line, in a status line. The tail lost is what stdio still held [I].
3. **A line merged with a stray partial line [V].** Output cut mid-line (a reset or a dropped connection) can leave a line such as `[tandem] test 1005 ok fra[tandem] test 1007 ok state ...`. A client that reads from the first `[tandem] test` marker takes it for the reply to 1005 and loses 1007's. The device escapes `[` in payloads, so reading from the last marker is safe: this suite's client does that, and `fault.proxy.stray-partial-line` checks it.
4. **Protocol v2 has no per-line integrity check [V].** A corruption that stays well formed, such as one hex digit of a frame hash, is accepted by any v2 client. Only a comparison catches it, which is why `fault.proxy.corrupt-terminal-value` is reported as info. Dumps are protected end to end by their hash; terminal values are not. If a hardware link ever corrupts bytes [HW, ?], a line checksum in a later protocol version would make this detectable.
5. **`ev=slow` never appears natively [V, NATIVE].** A count of slow lines (one per role load) can only be checked on a device.
6. **Evidence for ADR-0004's two slots, natively [V, NATIVE].**
   - In one earlier fast run, a real SIGKILL during a save left a slot at 0 bytes, twice in 3 kills. Each next power-on resumed from the other slot, at a save ADR-0004 allows. The suite counts these as `torn_slots_seen`; that run used the looser rule (finding 7), which counts a last tear again in the closing boot, so its two may have been one [I]. Under the strict rule, 640 kills under load tore 6 slots, each resumed from the other.
   - A power cut at the first save, with no earlier good record, gives the documented "Your saved progress could not be read" notice and a fresh start (`fault.power-cut-first-save`).
7. **Suite: five ways it could pass or stay silent wrongly (fixed) [V, NATIVE].** Found by independent review, each reproduced before its fix and caught after it. Each fix has unit tests, and the mutation check has a mutant for each guard.

   | Gap | Reproduction | Before | After |
   |---|---|---|---|
   | The suite never looked at the panel: `frame` and `dump` hash the engine's buffer, `presents` counts calls | `screen.cpp`'s `pushImage` replaced by `(void)frame;`, built with `-DFW_SRC_DIR` | Fast mode's 37 results identical to a correct build's | 21 cases fail: "the panel shows ..., not the frame ..." |
   | The allocation counts rode on `mem`, within 20 B of the 256 B limit, and their absence was a `skip` | ` psram_total=0 psram_free=0` added to the firmware's `mem` line | `alloc.flat-10-switches` skip, exit 0 | The counts arrive through `native`; the case fails for the kept memory. A bridge without `native`: every stage C case `error` |
   | A session that died before its first case dropped its cases | A wrapper that exits 134 for the proxy session; `--cases 'fault.*'` | Exit 0, the 12 proxy-session cases absent | All reported as `error` (13 with `fault.input.stale-cut-command`), exit 1 |
   | Random kills accepted the device dying by itself, and counted any shorter save file as torn | A wrapper adding `--power-cut-on-save 0` to the random-kills session's second boot | Pass, `torn_slots_seen=1` | Fail: the link failed before the suite's kill; exit 77, not -9 |
   | Without `--oracle`, the walkthroughs and C0 to C4 passed having compared nothing; C4's `loads == 11` counted the loop's own iterations | The suite run without `--oracle`; a menu stub whose switches never show the role list | 8 of 11 cases pass, 6 having compared nothing; the stub passes with 5 loads for 4 switches | Exit 2 (`--oracle` is required); the stub fails with 1 load |

   On a correct build none of the fixes changed a case's result: the fast run's 37 cases have the same results and observations before and after, and only the random kills' timing metrics differ.
   - Two follow-ups surfaced by the mutation check's runs and by running the random kills 8 at a time: (a) the last kill's torn slot survived into the session's closing boot, which has no record being written, and was reported as a difference (fixed: a tear no save rewrote carries over; unit tests from the counterexample); (b) kills that tore the session's first two saves left no good record, and the documented "could not be read" notice failed the resume check (fixed: the kills start after one acknowledged save; that path is `fault.power-cut-first-save`'s). After both: 48 of 48 parallel `fault.random-kills-3` runs and 32 of 32 parallel `fault.random-kills-20` runs pass, with 640 kills and 6 torn slots, all classified as tears.
   - The first version of the `native` verb held a possible `native` line until a byte ruled it out. A command cut right after its id then reached the firmware together with the next command's `@`, so the stale-line rule couldn't drop it and the next command went unanswered (`fault.input.stale-cut-command` fails on that build). The bridge now hands held bytes on at the end of each read.

8. **Suite: four more evidence gaps, found by black-box controls (fixed) [V, NATIVE].** An independent set of controls (`evidence/run_controls.py`) ran the suite with one fault fed in through a wrapper. On `d60b536` before the fix:

   | Gap | Control | Before | After |
   |---|---|---|---|
   | Unexpected boots were checked in a few fault cases only, and only on the current power-on's client | An extra boot injected just before the to-ending session's first `reset` | `endurance.both-roles-to-ending` pass, exit 0 | fail: `boots the suite didn't cause: [...]`. The same in the stage C session: every case of the session fails (before, only C4 and S3 did, S3 as `skip`) |
   | Results named `--repo`'s revision but recorded the binaries by name and size only | Binaries from one tree, `--repo` another | The results claim the other revision; nothing identifies the binaries | `toolchain` holds each binary's SHA-256 |
   | `results.json` and `summary.md` were opened for writing under their final names | An audit hook on `open` | both opened in place | neither: a temporary, then a rename |
   | A `--cases` filter that matched nothing ran anyway; a non-matching pattern beside a matching one was ignored | `--cases no.such.case` | exit 1, by accident (the reference check had nothing to check) | exit 2 before anything runs, naming the pattern |

   After the fix, all 14 controls hold on `d60b536` except `wrapper-transparent`. That control expects an engine where `alloc.flat-10-switches` passes (upstream with PR #32); on the `d60b536` engine that case fails, as recorded above. The "before" column comes from the same controls run on the suite as it was just before the fix (a scratch tree using the same binaries). `revision-label` couldn't be judged there, because that tree isn't a checkout; the reviewers' own run showed the mislabel. Each fix has unit tests (`FinalizeBoots`, `Files`, `test_a_cases_filter_that_matches_nothing_is_a_usage_error`). The fixes also corrected a misattribution: a case made before its group's first session was charged to the previous group's session (`fullsize.fixture` recorded the random kills' card as its `fixture`).

9. **Suite: unplanned boots the client never read (fixed) [V, NATIVE].** An independent negative-controls review fed reboots in through a wrapper between the suite and the D2 test build. Before the fix, three attacks passed with exit 0, though the bridge had recorded each one:

   | Attack | Before | After |
   |---|---|---|
   | v4: a full software reboot after the session's last command (a new boot id in `serial-02.log`) | `fullsize.24k.r1-walkthrough` pass | fail: 1 restart and 3 boots recorded, the session caused 0 and made 2; never read: the new id |
   | v3: `esp_restart()` just before a planned unplug | the walkthrough passes; in the stage C session every case passes (`s3-status-summary` too: the killed boot printed nothing) | fail: every case of the session (5 restarts recorded, 4 caused) |
   | v1: a reboot before a planned reset, its status line dropped | `fault.reset-in-menu` pass | fail: 2 restarts recorded, 1 caused; 3 boots, the hidden id never read |

   The wrapper with no fault still passes. Since the fix: unit tests (`BootRecords`, the three attacks as the bridge records them; `CloseConfirms`; two more `FinalizeBoots` tests).

   Mutation check of the new guards (scratch copies), 14 mutants:
   - 11 killed by the unit tests.
   - 2 more (a reset or the injected reset not counted) killed by the suite itself: the correct build's reset cases fail.
   - The hellos are a second line. With either one removed, the record check still fails v3 and v4, and the hello at close is also killed by its unit test.

   Also: a scene number read from an error screen raised `ValueError` (`int('')`) and stopped the session with no diagnosis. Now the case fails naming the screen: the TOML build run as D2 gives "after loading r1: the device isn't on a scene (... error=capacity/r1.toml: file not found ... screen=error ...)".

## Attention saved [I]

A hardware stage C session needs a person at the device for its physical steps and for timed key presses in C1 to C4.

This suite does not replace that session. The device, its card, its USB console and its heap stay [HW]. What it changes [I]:
- **Earlier regressions.** A regression these cases exercise (role loading, switching, saving, resuming) shows up here in under 20 seconds, before a hardware session is booked, rather than during one. A regression outside what they exercise does not.
- **Fewer timed key presses.** With a device running the test build, the same steps over the same protocol would replace C1 to C4's timed key presses. That leaves the physical steps to a person: card moves and the unplug.
- **A cheap first check.** The deep mode's thousand switches and hundreds of power cycles cost minutes of machine time and no one's attention. A device run could then be shorter, confirming the native result rather than searching.

## Limitations

- **NATIVE only.** These results cover:
  - the firmware's and engine's logic;
  - the test build's protocol code;
  - the native model's file system (host files, not FAT on an SD card);
  - the native model's heap (operator new/delete under a 300 KiB budget, not the ESP32-S3's allocator, fragmentation or PSRAM);
  - the native model's timing (virtual time; computation takes none).

  Nothing here is evidence about the device's USB CDC, card, power behaviour or performance [HW].
- **`ev=slow` never appears** natively, so a count of slow lines can't be checked here.
- **Kill timing.** Where a random SIGKILL lands is timing-dependent. The suite checks that every outcome is one ADR-0004 allows, and reports which as metrics. A host's SIGKILL tears a file differently from a power cut on FAT.
- **The `native` verb is native-only.** The panel check and the allocation counts exist only on the virtual board; on a device, the panel and the heap stay [HW].
- **The twin shares the engine.** A bug in the engine itself is in the reference too, so comparison can't see it. Only the suite's invariants can (D-SAVE-STALE-SCENE-SHARED: 5 cases). The engine's own tests remain the first line for engine logic.
- **The oracle** re-implements tandem-headless's loop (`screen_oracle.cpp`, 172 lines). Each boot's final frame and saves are crosschecked against tandem-headless, but intermediate points only against the oracle.
- **Corruption that stays well formed** (a hex digit changed in a hash) is invisible to any protocol v2 client. Only comparison catches it (`fault.proxy.corrupt-terminal-value`, reported as info).
- **One fixture in fast mode:** a synthetic adventure of representative full size (two roles, 49 and 43 scenes, linear "Go on" moves, a flag set every sixth scene, no items), plus the reference adventures. No puzzles or `show_if` paths beyond the two walkthroughs. Deep mode (and the compiled-content suite's fast mode) adds the full-size fixtures, which have items, prompts, flags and `show_if` paths: [native-d2.md](native-d2.md#full-size-fixtures).
- **Mutation scope.** A mutation check covers the predicates it mutated, not the suite's correctness.
- **Build records** cover the sources listed under "Build records": of the M5 libraries, their pins, install metadata and M5Cardputer's sources, not the other libraries' sources. tandem-headless is covered only as the native tree builds it; the standalone one is refused.
- **`pending` and `sync`'s wait are unchecked here.** After `sync` nothing is pending, so a `frame` that always reports `pending=0`, or a `sync` that answers while a frame is still pending, passes every suite. Only `frame` taken mid-reveal could tell, and at `--pace 0` the reveal can finish before that `frame` is read. A `frame` that always reports `pending=0` passes both suites here [V, NATIVE, 2026-12-21]. In the protocol fault experiment of the same day, the firmware's host tests caught the `sync` fault and no test caught the `pending` one [S].
- **Where it runs:** CTest runs the unit tests and fast mode on both builds (README, ["Tests and CI"](../../firmware/native-experiment/README.md#tests-and-ci)); deep mode, the mutation check and the negative controls run on demand. Python stdlib only. No real story content was used.

## Provenance

- **Tandem:** the results labelled `d60b536` used engine and firmware at `d60b536` (before PR #32), with the test build and the native harness merged in, measured before adoption. The earlier results used upstream `main` at `c39daaf`, which includes PR #32.
- **Fixture:** `stage-c/fixture.py`, specified by its own code: a fixed word list, an LCG and fixed seeds. Adventure `stagec_capacity`, roles r1 (23,350 B of text, 49 scenes) and r2 (20,603 B, 43 scenes), seed base 20261220. It holds only neutral generated words, no real story content.
- **Seeds:** suite `--seed 20261220` (fault proxy and random kills).
- **Libraries:** M5GFX 0.3.1, M5Unified 0.3.1 and M5Cardputer `2d4fa66` (its metadata still says 1.1.1), installed by PlatformIO Core 6.2.0 into the worktree's own `.pio/libdeps`.
- **Toolchain:** Apple clang 21.0.0, CMake 4.5.1, SDL2 2.32.74 (sdl2-compat, Homebrew), for the native harness's M5GFX SDL panel, Python 3.15.2 (stdlib only), macOS 26.7.3 arm64.

# Native D2: the compiled-content firmware on the virtual board

Does the native harness exercise the compiled-content firmware (`env:cardputer-d2`, `TANDEM_COMPILED_ROLES`, D2) as thoroughly as the TOML firmware, and can it prove that the compiled path ran? This note records the D2 native builds, the evidence of which role reader ran, the controls that guard it, and the results. Written 2026-12-20 on macOS (Apple silicon), with no device attached.

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved. Every result here is **NATIVE**: the firmware's logic against a model of the board, never the device.

## Status

| State | What |
|---|---|
| Implemented | `tandem-fw-native-d2` and `tandem-fw-native-test-d2` (CMake, `NATIVE_D2`, on by default); content-open counting and a content log on the virtual card; the bridge's `native` verb reports this boot's content opens and the card's state, and takes board actions (card out and in, read and write faults); `stage-c/stagec.py run --backend d2`, with compiled-only cards staged by the tree's own `tandem-headless compile`, both references reading packages (`tandem-stagec-oracle --compiled`, `tandem-headless --compiled`), four D2 controls and residency checks; full-size neutral fixtures; parity and mid-game save hand-over between the builds; package faults and storage recovery; package lifetime over 1,000 switches; a `backend` observation in every case of both backends |
| Automatically validated | Registered with CTest (`native_stage_c_d2`, with the stage C unit tests in `native_stage_c_unit_tests`); where these run (locally, and in CI once the workflow's native job exists) is in the README, ["Tests and CI"](../../firmware/native-experiment/README.md#tests-and-ci). **At adoption** [V, NATIVE, 2026-12-22; upstream `cf670a9` with this harness merged, macOS arm64, Apple clang 21.0.0]: D2 fast mode gives 68 pass and 1 info in 49.4 s, and stage C's 232 unit tests pass (`ctest --test-dir build-fw-native`). **History**, measured on the research line before adoption (2026-12-20): 180 stage C unit tests pass (under `unittest`, also with `python3 -I`). A boot the suite didn't cause fails every case of its session, results are written atomically with each binary's SHA-256, and an unmatched `--cases` pattern is a usage error ([native-stage-c.md](native-stage-c.md), findings 8 and 9: each session's boots are also checked against the bridge's own records); on a correct build these changed no D2 or TOML result. D2 fast mode on this branch's engine (`d60b536`, before PR #32): 67 cases, 65 pass, 1 fail, 1 info, about 49 s; two runs give identical results, observations and exact metrics. The failure is `alloc.flat-10-switches`, as in the TOML suite on this engine. D2 deep mode adds 1,000 switches on the capacity and 32 KiB fixtures ("Endurance"). The TOML fast suite is unchanged: 38 cases, the same results, observations and exact metrics as the earlier `d60b536` baseline, plus new observations only (`backend`, `backend_detail`, `backend_expected` and `fixture` in every case, `fixture.*` digests in `env.fixture`) and one new metric (`crosschecks_skipped` 0). The native scenarios' reports gain `sd.packageOpens`, `sd.roleTomlOpens` and `sd.adventureOpens`, their other figures unchanged |
| Interactively tested | **Nothing** |
| Hardware-validated | **Nothing.** No D2 image has run on a device in this work [HW] |

"This branch" here is the harness on the engine at `d60b536`, before PR #32, as measured on the research line before adoption. Results on `main` (with PR #32) differ where a result says so.

## The builds

| Target | Firmware | Version (`hello fw=`, status lines) |
|---|---|---|
| `tandem-fw-native` | the game build, TOML | `0.1.0-native` |
| `tandem-fw-native-d2` | the game build, compiled roles | `0.1.0-native-d2` |
| `tandem-fw-native-test` | the test build, TOML | `0.1.0-native-test` |
| `tandem-fw-native-test-d2` | the test build, compiled roles | `0.1.0-native-d2-test` |

The D2 targets compile the same firmware sources with `-D TANDEM_COMPILED_ROLES=1` on every firmware object, as `env:cardputer-d2` does. `main.cpp` passes it to the engine as `Game::Options::compiledRoles` [V SRC `firmware/cardputer/src/main.cpp`]. **`tandem-fw-native-test-d2` is a build the device doesn't have:** `env:cardputer-test` reads TOML. It exists so the test protocol and native stage C can drive the compiled path. `-DNATIVE_D2=OFF` leaves the D2 targets out.

## Proof that the compiled path ran

The compiled build reads `<stem>.tpk` and never a role's TOML; the TOML build reads `<stem>.toml`; both read `adventure.toml` [V SRC `engine/src/game.cpp` `openRole`, `openPackage`]. The harness turns that into evidence:

- **Content opens on the virtual card** (`board/native_vfs.cpp`). Every open for reading under `/tandem/adventures/`, refused or not, is counted by kind: role package, role TOML, `adventure.toml`. The counting uses no heap, so the heap model's figures stay the firmware's (the TOML suite's heap metrics are unchanged to the byte).
- **The content log** (`--content-log <path>`, both binaries). Each open is appended at once as `<boot id> pkg|toml|adv <card path>`. The log is kept across boots and written without buffering, so a boot ended by SIGKILL leaves its evidence too.
- **The `native` verb** (bridge only) adds `pkg_opens=`, `toml_opens=` and `adv_opens=`: this boot's opens so far.
- **The version:** `-d2` in `hello`'s `fw=` names the compiled build.

**A session's backend** is `d2` only if its content log shows role packages and no role TOML, *and* every `hello` said `-d2`. It is `toml` only if the log shows role TOML and no package, and no `hello` said `-d2`; `none` if no role file was opened; anything else is `mixed` (`stage-c/backend.py`). The suite's options never decide it.

**Every case records** (both backends):
- `backend`: what its session's firmware showed;
- `backend_expected`: what the case expected (the suite's backend, or the other one for the controls that run the other build on purpose);
- `fixture`: `<card variant>:<digest of the card's adventures>`.

A case whose `backend` differs from `backend_expected` fails, whatever it found otherwise (`info`, `xfail` and `skip` included). A case outside a session sets its own: `env.fixture` from what was staged, `reference.oracle-matches-headless` from the readers the references reported (the oracle prints `"compiledRoles"`; `tandem-headless` prints `"compiled"`). At every compared point, the boot's reader so far must also be the expected one or none yet.

**A D2-only observable that a TOML parse can't fake** (`d2.package-held-whole`): the compiled build holds a role's package whole, in one block, for the role's life (`ImageSource`). Each role load adds at least the package's bytes and at most 8 blocks to live memory at the role list. A TOML load of the same role adds 109 blocks and 37,120 B [V, NATIVE, measured by hand on r1]; the D2 load adds 2 blocks and 26,617 B for a 26,432 B package.

## Fixtures

`stagec.py run --backend d2` stages its cards with the tree's own compiler: `tandem-headless compile --content <toml root> --adventure <dir> --out <compiled root>` for every adventure (the synthetic `capacity` fixture, `example`, `lighthouse`). `compile_root` refuses a staged folder holding anything but `adventure.toml` and the packages the report names, and a package whose bytes don't match the reported SHA-256. So **no role TOML reaches a compiled card**: a fallback to TOML can't play there, and fails loudly.

| Card variant | What | Played by |
|---|---|---|
| `stagec`, `reference` | compiled-only: `adventure.toml` and the packages | the D2 cases (the stage C and comparison cases, run unchanged) |
| `stagec-toml`, `reference-toml` | the TOML forms | the D2 build, as a control |
| `stagec-mixed` | both forms: each role's TOML with its package beside it | both builds, as controls |

`env.fixture` records every package's SHA-256 and size, its TOML's SHA-256, and a digest of each card variant. On this branch [V]: r1.tpk 26,432 B `a6270387…`, r2.tpk 23,300 B `69bade66…`, compiled from r1.toml 23,350 B `9becd206…` and r2.toml 20,603 B `256aa404…`.

### Full-size fixtures

The capacity fixture is a chain of "Go on" moves: right for sizes and loads, but it has no items, prompts or conditions. `stage-c/fixture.py` also generates two **full-size neutral fixtures** with the shape of a full-size adventure. It uses the capacity fixture's word list and LCG, so no third generator was written. Each role has:
- scenes with 5 to 9 visible actions;
- items taken in one scene and used in the next, some carried to the ending;
- flags set and cleared;
- a dial (a prompt) per scene whose answer is written in the other role, as its `clue` says;
- `show_if` paths on actions and details (`flag`, `!flag`, `has:`, `!has:`);
- a `walkthrough.toml`.

The texts are generated neutral words only. `stagec.py fixture --fullsize --out <dir>` writes them; `tandem-headless compile` stages them.

| Fixture / role | Scenes / items / flags | Actions / prompts / `show_if` | TOML | Package [V, this tree's compiler] | Walkthrough: steps / saves | Plays on |
|---|---|---|---|---|---|---|
| `fullsize_24k` r1 | 10 / 7 / 16 | 60 / 9 / 81 | 24,570 B | 21,739 B | 57 / 38 | both builds |
| `fullsize_24k` r2 | 9 / 4 / 13 | 50 / 8 / 61 | 22,600 B | 20,379 B | 47 / 31 | both builds |
| `fullsize_32k` r1 | 12 / 8 / 20 | 74 / 11 / 98 | 36,100 B | 32,672 B (96 B under the limit) | 70 / 47 | compiled build only |
| `fullsize_32k` r2 | 11 / 5 / 17 | 64 / 10 / 79 | 26,900 B | 24,071 B (about 23.5 KiB) | 60 / 40 | compiled build only |

**Why these sizes.** `fullsize_24k`'s TOML files are as large as the TOML path takes (24,576 B), so both builds play the same content. Its packages are about 22 KB: the TOML's keys and quoting don't reach the package. A package near 24 KiB needs more TOML than the TOML path allows, so `fullsize_32k`'s r2 provides one, and its r1 a package near 32 KiB. The fixtures are synthetic: no real content is used or copied.

**How the walkthroughs play natively.** The generator plays each walkthrough on its own model of the content's rules: visibility, effects, gotos. That model numbers the menu entries, so the walkthrough becomes test-protocol commands. After a wrong answer the engine leaves the player at the prompt, and the retry is typed there. The suite then checks the model against the engine: after every step, the native screen kind, scene, flags and items must equal the model's (the `steps_checked` metric), and at every look the oracle, playing the same commands, must show the same. Every revealed screen stays under 1,000 characters, so the typewriter (60 characters a second) finishes inside the protocol's 20 s `sync`. tandem-headless checks every walkthrough independently (`walkthrough --compiled --packages`), TOML against package after every step (57 and 47 saves, 9 and 8 resumes compared for `fullsize_24k`), and packages alone for `fullsize_32k`. The content validator (`tools/validate`, run with Python 3.14) finds `fullsize_24k` valid, with no warnings. It refuses `fullsize_32k` for its size, as expected.

| Case | Backend | What |
|---|---|---|
| `fullsize.fixture` | both | shape, sizes within their bands, generated twice the same, tandem-headless walkthroughs, hashes |
| `fullsize.24k.r1-walkthrough`, `fullsize.24k.r2-walkthrough` | both | the whole walkthrough: looks at a third, at a save past half holding items, after an unplug there (must resume there) and at the ending; each equals the oracle and the model; every boot's saves equal the oracle's; the load's live-memory step |
| `fullsize.32k.r1-walkthrough`, `fullsize.32k.r2-walkthrough` | d2 | the same, on the compiled build only |
| `fullsize.32k.r1-refused-by-toml-build` | toml | the TOML build refuses the role: error screen "fullsize_32k/r1.toml: the file is larger than 24576 bytes, the limit for a role file", Enter stops there again, nothing written |

The full-size cases run in fast mode with `--backend d2`, and in deep mode with the TOML backend. The TOML fast suite is unchanged.

**Load step, NATIVE:**

| Role | D2 | TOML |
|---|---|---|
| `fullsize_24k` r1 | 4 blocks, 21,943 B (package 21,739 B) | 259 blocks, 34,613 B |
| `fullsize_24k` r2 | 4 blocks, 20,577 B (package 20,379 B) | 210 blocks, 31,027 B |
| `fullsize_32k` r1 | 4 blocks, 32,884 B (package 32,672 B) | refused |
| `fullsize_32k` r2 | 4 blocks, 24,270 B (package 24,071 B) | refused |

## Parity and save compatibility between the builds

These run with `--backend d2` (fast mode). They need `--control-native` (the TOML test build) and the content that both builds play, `fullsize_24k`.

**`d2.parity.fullsize-24k`.** The TOML build plays each role's whole walkthrough on the TOML card, as the D2 build did in `fullsize.24k.<role>-walkthrough`: the same looks and the same unplug and resume.
- Each build equals its own reference: the TOML oracle and tandem-headless for the TOML build, compiled ones for D2.
- At every look the two builds give the same frame hash, screen-text hash and state (8 looks).
- Every boot's save files are byte-identical between the two builds.
- The case's `backend` is `toml` (its sessions run the TOML build) and `backend_expected` is `toml`.
- D2 native equals TOML native, and each equals its own oracle. So the oracle reading packages agrees with the oracle reading TOML too.

**`d2.saves.toml-written-d2-resumes`, `d2.saves.d2-written-toml-resumes`, `d2.saves.round-trip-toml-d2-toml`.** These hand progress over between the builds mid-game, hop by hop, on `fullsize_24k` r1 (`d2_save_chain`).
1. The first build plays from a fresh start to a save past half. At that point it holds 3 items and 7 flags (`chamber_04`), in 2 save files of 358 B in all.
2. Each hop's save files go onto the next build's card. That build resumes exactly where the model saved: the same scene, flags and items, and at the half-way save the same screen as `fullsize.24k.r1-walkthrough` showed when resuming from its own saves. It writes nothing on resuming.
3. It plays on: to the next hand-over point, or in the last hop to the ending. The ending must equal the walkthrough's: the model's end state, the same screen, and the same save files byte for byte.

The two-hop cases hand over once, each way. The round trip has three hops: the TOML build to half-way; the D2 build from there to the first save past three quarters that holds items (`chamber_06`, 12 flags, 3 items, 448 B of saves); the TOML build from there to the ending (`chamber_09`, 16 flags, 2 items). Each look and each boot's saves equal the hop's own reference, whose saves start from the same files. `backend` records the builds in order (`toml+d2`, `d2+toml`, `toml+d2+toml`), the same as `backend_expected`.

Results [V, NATIVE]: all four pass.

Negative controls for the hand-overs [V, NATIVE, 2026-12-21; scratch copies, run with `--cases 'fullsize.24k.r1-*' --cases 'd2.saves.*'`]:

| Fault | Round trip | Two-hop cases |
|---|---|---|
| The hand-over gives every later hop the first hop's saves: the middle hop's progress is dropped (suite patch) | fails: hop 3 resumed at `chamber_04` with 7 flags, the save holds `chamber_06` | pass: they have no middle hop |
| One byte flipped in the middle of every handed-over save file (suite patch) | fails: hop 2 resumed on the "could not be read" notice at `chamber_00` | fail the same way |
| The D2 build's saves drop the player's items (engine mutant in `persist()`, built into `tandem-fw-native-test-d2` only) | fails: hop 2's saves differ from its reference, hop 3 resumes without items | fail; `fullsize.24k.r1-walkthrough` fails too |

Negative control: the TOML card was changed from the packages by one letter in r1's ending text, and the suite run again.
- `d2.parity.fullsize-24k` fails: the end frames differ.
- The hand-over cases still pass: each build agrees with its own reference.
- `fullsize.fixture` fails too: tandem-headless sees that the staged package isn't what the TOML compiles to.

The same letter changed at the *start* of that long ending text is invisible to the parity case, because the ending screen shows the text's last rows. Only `fullsize.fixture`'s tandem-headless walkthrough, which compares screen text after every step, catches that one. A look compares the screen as shown, not the whole text.

## Package faults and storage recovery

Every case here starts from real progress: the save files `fullsize.24k.r1-walkthrough` made past half (3 items, 7 flags), put on a fresh card before the first boot. The faults use the bridge's board actions (`@tandem <id> native <action>`: card out and in, read and write errors; [native-stage-c.md](native-stage-c.md), "The `native` verb").

**`d2.package.*` (D2 fast).** Each case damages r1's package, or makes it incompatible, on a card holding that progress.
1. Choosing r1 stops on the error screen. It names the package and the problem, exactly as listed below.
2. Enter tries again and stops there again ("Still failing after 1 retry.").
3. The save files are untouched throughout.
4. Both screens equal the compiled oracle's, reading the same damaged card. (tandem-headless isn't asked: its `--compiled` compiles a fresh package from the TOML beside it.)
5. Then the player's fix: the card comes out, the good folder goes back, the card goes in, Enter. The firmware mounts the card again. The role resumes exactly at the save: the model's state, and the same frame and screen as the walkthrough's own resume.
6. It plays on to the ending, which matches the walkthrough's screen and save files byte for byte.

| Case | The damage | The error after `fullsize_24k/r1.tpk: ` [V, NATIVE] |
|---|---|---|
| `truncated` | the first half of the file only | the package is cut short |
| `header-byte-changed` | byte 50 (reserved, under the header CRC) | the package header is damaged |
| `index-byte-changed` | a byte in the middle of the global block | the package index is damaged |
| `scene-byte-changed` | a byte in the middle of the scene chunks | a scene in the package is damaged |
| `missing` | no `r1.tpk` | the package is missing |
| `newer-format` | oldest reader (bytes 10–11) set to 127 | the package needs a newer engine |
| `older-format` | container version (bytes 8–9) set to 1 | the package was made for an older engine: compile it again |
| `other-role` | r2's package as `r1.tpk` | the package is for another adventure or role: compile it again |
| `other-start-scene` | r1's `start` in `adventure.toml` changed to `chamber_01` | the package is for another adventure or role: compile it again |

**`d2.package.other-content-version-plays` (D2 fast).** r1 is compiled again from TOML that differs only in the saved scene's title ("The Other …"). Only r1's package changes. The old save resumes on it, by design: the device checks only adventure, role and start, as `docs/content-format.md` says.
- The resumed scene shows the new title. The state is the save's.
- The game plays on to the ending.
- Every look and every boot's saves equal the compiled oracle reading the new package.

**`storage.*` (D2 fast; TOML deep).** The references can't model a card that comes and goes or a read or write that fails. These cases check against the generator's model and against the walkthrough's own screens instead (the walkthrough's screens equal the references).

| Case | What happens | Result [V, NATIVE] |
|---|---|---|
| `card-absent-at-power-on` | power on with no card | The adapter's "No SD card" screen; Enter leaves it there. Card in, then Enter: the library. r1 then resumes at the save, as in the walkthrough. Nothing is written |
| `card-pulled-mid-game` | the card is pulled after resuming | The next move plays and the footer says "Saving failed! Progress may be lost."; the card's files are unchanged. Card back in: the move after saves (`card=mounted`: the firmware mounted it again first). After an unplug, r1 resumes at that move |
| `read-error-mid-load` | the role file's first read fails (`role-read-errors 1`), card mounted. Since 2026-12-21 the card holds both forms (`fullsize-mixed`: each role's TOML with its package beside it), so a build that turned to the other form when its own can't be read would play on | Error `fullsize_24k/r1.tpk: the package can't be read` (TOML: `fullsize_24k/r1.toml: the file can't be read`). Nothing is written; Enter resumes at the save |
| `write-error-during-save` | the next save write fails after its slot opened (`save-write-errors 1`) | The move plays; the footer warns; the slot being written is left empty (`slot0/r1.sav`, 0 B), and the other keeps the previous save. After an unplug r1 resumes at the previous save. The same move then saves, and after an unplug resumes there |

`bridge.native-actions` (D2 fast; TOML deep) covers the actions themselves:
- each known action changes `card=`;
- six malformed ones answer `err native bad-action` and change nothing;
- an upper-case line and one over 40 characters reach the firmware, which answers `err native unknown-verb`.

A stale mount, observed [V, NATIVE]: after a card is pulled and put back at the role list, choosing a role reads through the stale mount and stops on `fullsize_24k/adventure.toml: the file can't be read`. Enter (a reload, which remounts first) then plays. This follows the engine's documented rule: one request, one attempt, and a refresh only on a reload or after a failed save. The cases above go through Enter, as a player would.

**Controls.** Each was run on the same binaries with these subsets; none passes.

| Control | Expected | Result [V, NATIVE] |
|---|---|---|
| The fault left off the card (harness patch) | `d2.package.*` fail | all 9 fail (the role loads; Enter opens actions) |
| The fix left off (the damaged folder stays) | `d2.package.*` fail | all 9 fail at "after the fix": still on the error screen |
| The oracle reads the good card while the firmware reads the damaged one | `d2.package.*` fail | all 9 fail: frame, screen row 0 (`Error` against the scene's title) and state differ |
| The title edit left off | `other-content-version-plays` fails | fails: r1's package unchanged, no new title |
| The client's `native` drops the action (board unchanged) | `storage.*` and `d2.package.*` don't pass | storage: 3 fail, 1 error; package cases: 9 error (`the card isn't back in`) |
| **Mutant:** `SdStorage::refresh()` returns true without remounting (scratch copy of `firmware/cardputer/src`, `-DFW_SRC_DIR`) | the cases that need a remount fail | all 9 `d2.package.*` fail (still the error screen after the fix); `card-pulled-mid-game` fails (the move after reinsertion can't save). `card-absent-at-power-on`, `read-error-mid-load` and `write-error-during-save` pass: equivalent for them. The first goes through the adapter's own remount in `startGame()`; the other two keep the card mounted |
| **Mutant:** `startGame()` remounts only on its first attempt | `card-absent-at-power-on` fails | fails: `Enter with the card in left the no-card screen` |
| The bridge case run on a build without the actions | doesn't pass | error: the reply has no `card=` |

## Endurance and the package's lifetime

**`d2.package-freed-on-leave` (D2 fast: ten switches) and `d2.package-freed-on-leave-switches-<n>` (D2 deep).** At every role list after a leave, live memory must be less than 1 KiB above the role list's reading before any role of the boot was loaded. A kept package would add its whole size, 20 KB or more. `alloc.flat-*` asks for exactly nothing kept; this check asks only that the package block went. So it still holds on an engine that keeps a few small blocks, as this branch's does.

**`endurance.fullsize-32k-switches-<n>` (D2 deep).** n switches between `fullsize_32k`'s roles, starting from fresh roles. r1's package is 32,672 B, 96 B under the limit. Each load is checked as in `switch_loop`, and the looks are compared with the references. `alloc.flat-`, `d2.package-held-whole-` and `d2.package-freed-on-leave-fullsize-32k` judge the same counts.

Results, D2 deep, `--deep-switches 1000` [V, NATIVE]:

| Case | Loads | Role list after a leave, above the reading before any role | Result |
|---|---|---|---|
| `endurance.switches-1000` (capacity fixture) | 1,001 seen, 49.0 s | 104 B max (2 blocks), alternating with 103 B | pass |
| `alloc.flat-switches-1000` | | 104 B kept, 1 B spread | **fail**, as `alloc.flat-10-switches` on this engine (before PR #32) |
| `d2.package-freed-on-leave-switches-1000` | 1,000 leaves | 104 B max, packages 23,300 B or more | pass |
| `endurance.fullsize-32k-switches-1000` | 1,001 seen, 55.1 s | 28 B max, 6 B spread (by the role just left) | pass |
| `alloc.flat-fullsize-32k-switches-1000` | | 28 B kept | **fail**, the same engine behaviour |
| `d2.package-held-whole-fullsize-32k` | | r1 loads add 32,884 B in at most 4 blocks for 32,672 B | pass |
| `d2.package-freed-on-leave-fullsize-32k` | 1,000 leaves | 28 B max | pass |

Live memory at the role list doesn't grow over 1,000 switches: the first and last readings sit within the spread above. A unit test feeds `freed_case` synthetic counts: a package kept on one leave fails, and so does 1,024 B kept. As a real-count control, the check measured with a role loaded instead of at the role list fails: `after leave 1 the role list held 26720 B more`.

## Controls

| Control | Expected | Result [V, NATIVE] |
|---|---|---|
| `d2.control.d2-build-on-toml-card`: the D2 build on a TOML-only card | error screen `capacity/r1.tpk: the package is missing`; Enter stops there again; no save written; the oracle (compiled) shows the same screens | pass; backend `d2` (packages opened, refused) |
| `d2.control.toml-build-on-package-card`: the TOML build on a compiled-only card | error screen `capacity/r1.toml: file not found`; the same otherwise | pass; backend `toml` |
| `d2.control.damaged-package-beside-toml`: the D2 build on the mixed card with r1's package header damaged (byte 50 flipped) and r1's TOML still beside it | error screen `capacity/r1.tpk: the package header is damaged`; Enter stops there again; no save written; the oracle shows the same screens. Not cross-checked by tandem-headless, which would compile a fresh package from the TOML | pass; backend `d2` (no role TOML opened) |
| `d2.mixed-card.d2-build-reads-packages`: the D2 build on a card holding both forms | plays r1, r2 and r1 again equal to the reference; reads packages only | pass; backend `d2` |
| `d2.mixed-card.toml-build-reads-toml`: the TOML build on the same card | the same play; reads TOML only | pass; backend `toml`. Frames and screens identical to the D2 build's at every point |
| **Mutant:** `main.cpp`'s `options.compiledRoles = kCompiledRoles` → `false` in `startGame()`, built as `tandem-fw-native-test-d2` (version still `-d2`) | the D2 suite fails | exit 1: 24 fail, 15 error, 4 pass (the fixture check, the two TOML-build controls and the reference check, none of which runs it). On the mixed card its frames, screens and saves equal the reference's; **only the evidence fails it** (`this boot read roles as toml, expected d2`; backend `mixed`). Again on 2026-12-21, with the 69-case suite: 57 fail, 7 error, 5 pass (the same four and `fullsize.fixture`) |
| The TOML test build passed as `--native` to `--backend d2` | the D2 suite fails | exit 1: 24 fail, 15 error, 4 pass (as above). 2026-12-21, 69 cases: 57 fail, 7 error, 5 pass |
| **Mutant (engine, 2026-12-21):** `openPackage` falls back to the role's TOML when the package is there but damaged, incompatible or for another role; a missing package still stops, and with no TOML the package's own error stays. Built into `tandem-fw-native-test-d2` only | the D2 suite fails | exit 1. 10 cases fail besides the known `alloc.flat-10-switches`: the 8 package-fault cases, `storage.read-error-mid-load` and `d2.control.damaged-package-beside-toml`. On the mixed full-size card, `storage.read-error-mid-load` reaches the scene instead of the error screen; on the earlier compiled-only card only its evidence failed it (backend `mixed`: the failed attempt to open the TOML is logged) |
| The same engine mutant, plus a harness mutant: `board/native_vfs.cpp` stops counting and logging role TOML opens (the evidence's own failure) | the D2 suite fails | exit 1, by behaviour alone: `d2.control.damaged-package-beside-toml` and `storage.read-error-mid-load` fail (backend `d2`; each reached the scene, not the error). The suite before these two controls passes everything but the known alloc case under this pair: the gap these two close |
| The D2 test build passed as `--native` to the TOML suite | the TOML suite fails | exit 1: 22 fail, 14 error, 2 pass (the fixture and reference checks) |

The mutant shows why the version string alone is not enough: the mutant still says `-d2`.

Why the damaged-package control exists: the other cards can't see a build that falls back to TOML only when it can. The compiled-only cards have no TOML to fall back to; the TOML-only card has no package, so its error is "missing"; on the mixed card every package is sound. The package-fault cases damage a package beside its TOML, but they see a fallback only through the content log. The damaged-package control sees it on the screen, and `storage.read-error-mid-load`, now on a card holding both forms, sees a fallback after a failed read the same way.

## Guard mutation check

Each guard that decides or records which reader ran was broken in turn, in a scratch copy of `stage-c/`: one change per mutant. A mutant is killed when a unit test fails on it. The unit tests that didn't kill a mutant were followed by six control runs, each feeding the suite one fault the guards must catch:

| Control | The fault it feeds |
|---|---|
| C1 | the route-to-TOML firmware mutant (still `-d2`), on the mixed card |
| C2 | the TOML test build passed as `--native` |
| C3 | an oracle that drops `--compiled` |
| C4 | a tandem-headless whose `play` drops `--compiled` |
| C5 | a `compile` that leaves a role TOML on the card |
| C6 | a `compile` whose package is changed after its report |

On the unmutated harness, all six fail (exit 1).

| Guard (file) | Mutants | Result [V, HOST] |
|---|---|---|
| `classify_counts`: packages only, TOML only, both (`backend.py`) | 3 | killed by unit tests |
| `session_backend`: every hello `-d2`, at least one hello, no `-d2` on a TOML session, an unreadable log line (`backend.py`) | 4 | killed |
| `read_content_log` keeps unreadable lines (`backend.py`) | 1 | killed |
| `compile_root`: only `adventure.toml` and packages staged; each package's SHA-256 as reported (`backend.py`) | 2 | killed |
| `finalize_backend`: a wrong backend fails a case, `info`/`xfail`/`skip` included; the expectation isn't taken from what was seen (`stagec.py`) | 3 | killed |
| `join_backends` keeps both builds in order (`stagec.py`) | 1 | killed |
| the per-point reader check in `Session.compare` (off; mixed allowed) (`session.py`) | 2 | killed |
| the oracle's reported reader (`twin.py`) | 1 | killed |
| tandem-headless's reported mode (`twin.py`) | 1 | **survived the unit tests.** Under the mutant, C4 passed: nothing else catches a tandem-headless that plays TOML on a mixed card. Closed with a unit test (`test_a_headless_playing_the_wrong_form_stops_the_session`), which now kills it |
| `Session.seed_saves` refuses after the first boot (`session.py`) | 1 | **survived** (no test). Closed with `SeedSaves` tests, which now kill it |
| `fullsize.fixture`'s "no role TOML on the compiled full-size card" (`stagec.py`) | 1 | **equivalent:** `compile_root` refuses such a card first (C5), so the check can't fire while that guard stands. Kept as a second line |

Totals: 20 mutants, 17 killed by the unit tests at first, 2 survivors closed with tests, 1 equivalent.

The evidence itself is the harness's: the content log and the counters come from `board/native_vfs.cpp`. A counting bug that logged role TOML as a package would fool the evidence on the mixed card [I]. The compiled-only cards are the backstops, since no TOML is there to fall back to, and so is `d2.package-held-whole` (a TOML parse adds a hundred blocks or more). A fallback only when the package is damaged or can't be read slips past both. `d2.control.damaged-package-beside-toml` and `storage.read-error-mid-load` catch it on the screen, with the role TOML opens not counted at all (a harness mutant, see "Controls") [V, NATIVE, 2026-12-21].

## Results (NATIVE, fast mode)

**D2, this branch (engine `d60b536`), 2026-12-21: 69 cases, 67 pass, 1 fail, 1 info, 56 s on a loaded host [V].** These are:
- the 38 cases of the TOML suite, run on compiled-only cards;
- `d2.package-held-whole` and `d2.package-freed-on-leave`;
- the full-size cases (5), parity and hand-over (4), package faults (10), storage and the bridge's actions (5);
- the five controls.

Every D2 case shows backend `d2`. The TOML-build controls and the parity case show `toml`; the hand-overs show `toml+d2`, `d2+toml` and `toml+d2+toml`. Against the run of 2026-12-20 (67 cases), the differences are the deliberate ones: the round trip and the damaged-package control are new; the two-hop hand-overs name their looks and metrics by hop. `resumed.*` and `end.*` became `hop2-resumed.*` and `hop2-end.*`, and `save_files` and `save_bytes` (the saves handed over) became `hop1.save_*`, all with the same values; `hop1-written.*` and `hop2.save_*` (516 B at the end) are new; `storage.read-error-mid-load` runs on the mixed full-size card (`fixture` `fullsize-mixed:2dad244f2a56c763`); and the oracle cross-checks 116 boots, skipping 3 (110 and 2 before).
- `alloc.flat-10-switches` **fails, as in the TOML suite on this engine:** leaving a role kept 2 blocks, 104 B, at the role list (before PR #32). `d2.package-freed-on-leave` passes on the same counts: the package block goes on every leave.
- `d2.package-held-whole` passes: r1 loads add 26,617 to 26,720 B (2 to 4 blocks) for a 26,432 B package; r2 loads add 23,479 B (2 blocks) for 23,300 B. Later loads differ from the first by what the role list still held of the previous role (the `alloc.flat-*` cases judge that).
- `fault.proxy.corrupt-terminal-value` is info by design ([native-stage-c.md](native-stage-c.md), finding 4).
- `reference.oracle-matches-headless`: every boot of the sessions that ask for it is cross-checked. Those that don't are the D2 build on a TOML card, the damaged package beside its TOML, the package faults and storage cases, and the other-version case: `tandem-headless --compiled` compiles a package from the TOML beside it, so it can't show a damaged, missing or recompiled one. The oracle reads the card as it is.

The case list and every exact metric are the same in two runs with seed 20261220. Only wall times differ (`wall_s`, `detect_s`, `resync_detect_s`, `call_s`, `switch_wall_s_mean`).

**TOML, this branch: 38 cases, 36 pass, 1 fail, 1 info, 18.5 s [V].** The same results, observations and exact metrics as the earlier `d60b536` baseline, measured on the research line before adoption; every case shows backend `toml`. The native scenarios (15 pass, 2 xfail, 1 info) are unchanged too, with heap, SD counters, virtual time and snapshots equal to that baseline's.

## Release separation (2026-12-20)

[V] The four release envs (`cardputer`, `cardputer-diag`, `cardputer-d2`, `cardputer-d2-diag`) were built from three candidates, each both pure and with the harness merged in (measured on the research line before adoption).
- **Candidates:** upstream `c39daaf`, upstream `020e038`, and the keyboard-fix candidate `d4ea550` (built for comparison only).
- **How:** each tree is a detached scratch worktree, the merged ones an uncommitted merge. Each was built with `GIT_DIR=/nonexistent SOURCE_DATE_EPOCH=1797797384 pio run -e <env>` (PlatformIO Core 6.2.0), with its own libraries: the four pinned packages copied in, and the engine link made by PlatformIO for that tree, which the engine guard checked.
- **Result:** every release `firmware.bin` and ELF is byte-identical between the pure and merged trees:

| Env | `c39daaf` and `020e038` | `d4ea550` |
|---|---|---|
| `cardputer` | `9d56a83117a1c732fce41f01d07af3462c7107e39a8340e18778348ddcc5322f` (740,368 B) | `864123e01542558b096f4590cfc42d14db0a6c6fa3e4867f34ad46968d2ab447` (740,384 B) |
| `cardputer-diag` | `ca00d2ccef2329860a28ed7169985535e6be13be81cfe53fad7338dc42d1e433` (747,296 B) | `70f5a9a08a9ee95f2084a0c4c238c729680f56eb3a490c87427e668f7549be04` (747,312 B) |
| `cardputer-d2` | `78c9d2fb663f92e94d5b1169eae20f3415ca94469ecfc20330213229766df0a2` (740,384 B) | `8fb284afdb1e5c8c98b8dc39dfbd95e4af8c59928d71309bc848d8a1460e8af4` (740,400 B) |
| `cardputer-d2-diag` | `6ab57c9e4dec76d8522ec0c7bd6295386af2161f98165e175bc2eb670b59a903` (747,312 B) | `ce6a1479be92115d30e87cc5978efcd8acde352fd64f472386d6a2fbf4d26873` (747,328 B) |

The `c39daaf` hashes equal those of an earlier check of the same candidate. `020e038` changes only docs, and its images are the same. The keyboard fix changes every image (16 B larger), so the comparison does tell trees apart.

No release image holds `[tandem] test ` or `@tandem`. The merged trees' gate reports `"test_build": false` with no failures.

In each merged tree, `cardputer-test` builds only `tandem-test.{bin,elf,map}` and no `firmware.*`, and its `image-check.json` reads `"test_build": true` with no failures.
- **Images:** 752,752 B. `c39daaf` and `020e038` give `5d6adbf399aed482d93ebe8cce18c501a453df90bd3c01952550b9097348932f`; `d4ea550` gives `289f5f73ae122d8ff0e36483d4626fa723aeb5813897ddda962e379510a1a5f4`.
- **The gate by hand:** checked as a release image, the test image fails with 5 failures (protocol strings, `-test` version, hook objects and symbols in the map, hook symbols in the ELF). Checked as a test build with version `0.1.0-test`, it passes.

### At upstream `cf670a9` (2026-12-21)

[V] The same check at upstream `cf670a9` (`main` after the keyboard fix, PR #36; its tree is PR #36's head `2e5f16f`'s), pure and merged with the harness (measured on the research line before adoption).
- **How:** both trees are `git archive` exports, not worktrees. The merged tree is `git merge-tree --write-tree cf670a9 <harness>`, the same merge as an uncommitted one. Each tree got the four pinned packages copied in, and its own engine link from `pio pkg install -e <env>`, which downloaded nothing. The builds used `GIT_DIR=/nonexistent SOURCE_DATE_EPOCH=1797797384 pio run -e <env> -j 4` (PlatformIO Core 6.2.0).
- **Result:** every release `firmware.bin` and ELF is byte-identical between the pure and merged trees:

| Env | `cf670a9`, pure and merged |
|---|---|
| `cardputer` | `13d793eaf348b2df895be763e1d52ff7659af06041983e3035876b2409cdc628` (740,384 B) |
| `cardputer-diag` | `dd71514c02b023f61455b6ea163ed5dfba0a9507490dfb76b82d3dfaff09336f` (747,312 B) |
| `cardputer-d2` | `a9d4301abd9b892a951ae64d9812074e4cb47b25ae75d6cadd7c05ec0d9a9a43` (740,400 B) |
| `cardputer-d2-diag` | `00a0fb15e60b5365f349081f41a06afd39c9b578fb21dce0cc8e3b37398c3aba` (747,328 B) |

The images are the size of `d4ea550`'s but not the same bytes: `d4ea550..cf670a9` changes `main.cpp` (3 lines) and `tca8418.cpp` (14 lines). Each release ELF holds `applyKeyBatch`, so the keyboard fix's sources were the ones built.
- **Separation:** no release image holds `[tandem] test ` or `@tandem`, and the merged trees' gate reports `"test_build": false` with no failures.
- **The test image:** in the merged tree, `cardputer-test` builds only `tandem-test.{bin,elf,map}`: 752,752 B, `d5db9316766e8f92048eb513291e71674070eed218fc65a94bf19ce754b4db39`. Its `image-check.json` reads `"test_build": true` with no failures.
- **The gate by hand:** checked as a release image, the test image fails with the same 5 failures as above. Given its own version `0.1.0-test` as the release version, it fails a sixth way (a `-test` component). Checked as a test build with that version, it passes.

## Commands

Run from the root of a Tandem checkout, with PlatformIO's libraries installed into that checkout's own `firmware/cardputer/.pio/libdeps` ([native-stage-c.md](native-stage-c.md), "Commands"). These commands are zsh-safe.

```sh
cmake -S firmware/native-experiment -B build-fw-native -DCMAKE_BUILD_TYPE=Debug
cmake --build build-fw-native -j 4
cmake -S firmware/native-experiment/stage-c/oracle -B build-stagec-oracle
cmake --build build-stagec-oracle -j 4
python3 -B -m unittest discover -s firmware/native-experiment/stage-c/tests -t firmware/native-experiment/stage-c/tests
python3 -B firmware/native-experiment/stage-c/stagec.py run --backend d2 --native build-fw-native/tandem-fw-native-test-d2 --control-native build-fw-native/tandem-fw-native-test --headless build-fw-native/platform_headless/tandem-headless --oracle build-stagec-oracle/tandem-stagec-oracle --content content --seed 20261220 --out "$PWD/out/stagec-d2-fast"
python3 -B firmware/native-experiment/stage-c/stagec.py run --backend d2 --mode deep --deep-switches 1000 --native build-fw-native/tandem-fw-native-test-d2 --control-native build-fw-native/tandem-fw-native-test --headless build-fw-native/platform_headless/tandem-headless --oracle build-stagec-oracle/tandem-stagec-oracle --content content --seed 20261220 --out "$PWD/out/stagec-d2-deep"
```

`--cases <glob>` (repeatable) runs a subset, for example `--cases 'd2.package.*' --cases 'storage.*'`. The package faults and storage cases need `fullsize.24k.r1-walkthrough` in the same run (its save files are their starting point), so add `--cases 'fullsize.24k.r1-*'`.

The D2 test build by hand: stage a compiled card and talk to it over the test protocol (version 2, [test-build.md](test-build.md)), as to the TOML test build:

```sh
mkdir -p out/d2-card/tandem/adventures
build-fw-native/platform_headless/tandem-headless compile --content content --adventure example --out out/d2-card/tandem/adventures
build-fw-native/tandem-fw-native-test-d2 --sd out/d2-card --serial-stdio --pace 0 --content-log out/d2-content.log
```

**The mutant controls:** copy `firmware/cardputer/src` to a scratch folder and make one change there:
- route the D2 build to the TOML reader: in `startGame()`, `options.compiledRoles = kCompiledRoles;` becomes `options.compiledRoles = false;`;
- fall back to TOML when a package is damaged: copy `engine/` too (`-DFW_SRC_DIR` doesn't move it, so build from a copy of the whole tree, `git archive HEAD`). In `engine/src/game.cpp`'s `openPackage`, after `error = contentPath(...) + ": " + pkg::describe(why);`, when `why != pkg::Problem::Missing`, try `loadRole` into a `RoleContent` and on success set `role = std::make_unique<ModelSource>(...)` and return true (keeping the package's error otherwise);
- `SdStorage::refresh()` returns `true` without remounting;
- `startGame()` remounts only on its first attempt.

Configure a new build folder with `-DFW_SRC_DIR=<scratch>/src`, build `tandem-fw-native-test-d2` there, and pass it as `--native` to the D2 run above (a new `--out`). Each must exit 1 (the second and third with the subsets in "Package faults and storage recovery").

## Limits

- **NATIVE only**, with every limit of [native-stage-c.md](native-stage-c.md): host files instead of FAT on a card, the native heap model (operator new/delete, no fragmentation, not the ESP heap), virtual time. Whether the D2 image holds a package as one block on the ESP32-S3, and what that does to the largest free block, is [HW].
- **The D2 test build is native only.** The device has no test build that reads packages, so a device run of these steps needs a new env or the release D2 image without the protocol [HW].
- **The evidence is the harness's.** The content log and counters come from the virtual card, not from the firmware. They show which files the firmware asked for, not how it parsed them; the residency check and the comparisons with references that read packages cover that.
- **tandem-headless's `--compiled` compiles packages from TOML when the TOML is there.** On compiled-only cards it reads the staged packages as they are; on the mixed card it plays freshly compiled packages (byte-identical, the compiler being deterministic [V `docs/content-format.md`]).
- **One engine.** These results are on this branch's engine (`d60b536`, before PR #32).
- **Faults are the virtual card's.** A pull is a host flag and a stale mount; a read or write error is EIO from the interposed call; a damaged package is a host file changed between boots or while the card is out. How FatFs and the ESP32's SD driver report the same events, and whether a real write error leaves a slot empty, is [HW].
- **The storage cases compare with the walkthrough, not with a reference.** The references can't model a card that comes and goes, so those screens are compared with the walkthrough's own (which equal the references) and with the generator's model.
- **The parity and hand-over cases cover `fullsize_24k` r1 and r2 only:** `fullsize_32k` doesn't fit the TOML path.

## Provenance

- **Tandem:** this branch's engine and firmware are at `d60b536`, with the native harness merged in, as measured on the research line before adoption.
- **Packages:** compiled by this tree's own `tandem-headless compile` during each run; the hashes above are from the run. The run refuses a tandem-headless its build record doesn't vouch for (exit 3): a compiler linked before a change to `platform/host` would stage cards the tree can't make, and the suite would pass on them ([native-stage-c.md](native-stage-c.md), "Build records"). The record is the native tree's, so the headless is the one that tree builds.
- **Libraries:** M5GFX 0.3.1, M5Unified 0.3.1 and M5Cardputer `2d4fa66`, installed by PlatformIO Core 6.2.0 into the worktree's own `.pio/libdeps`.
- **Toolchain:** Apple clang 21.0.0, CMake 4.5.1, Python 3.15.2 (stdlib only), macOS 26.7.3 arm64.
- **Seeds:** suite `--seed 20261220`.

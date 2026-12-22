# Native firmware: the Cardputer firmware's sources on a virtual board

Can the firmware layer, the code that only ever ran on the device, be compiled for the host and exercised without the owner? This note records one narrow experiment, done 2026-12-20 on macOS (Apple silicon) with no device attached, and corrected the same day after two independent reviews (hardware fidelity, test method). The harness is [firmware/native-experiment](../../firmware/native-experiment/README.md).

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved. All results are **native** evidence: the firmware's logic against a model of the board, never the device.

The test build (protocol version 2) on the same board, driven by stage C ([native-stage-c.md](native-stage-c.md)), is in [native-test-build.md](native-test-build.md).

## Status

| State | What |
|---|---|
| Implemented | `firmware/native-experiment`: an opt-in CMake project that compiles `firmware/cardputer/src` (unchanged) with the real M5GFX 0.3.1 SDL panel and engine, header-only stand-ins for Arduino/ESP-IDF/M5Unified/M5Cardputer, and a virtual board. It also has a scenario suite with oracles and a targeted mutation check |
| Automatically validated | Registered with CTest; where it runs is in the harness README, ["Tests and CI"](../../firmware/native-experiment/README.md#tests-and-ci). Figures below the table |
| Hardware-validated | **Nothing.** N2 and N3 are about the firmware against the model; whether the device behaves the same is [HW] |

**At adoption** [V, NATIVE, 2026-12-22]: this harness on upstream `cf670a9` gives 19 scenarios, all passing (the overflow matrix 12 of 12), in about 6 s, and the mutation check kills all 21 meaningful mutants. From the repository root, after the harness README's [Build](../../firmware/native-experiment/README.md#build):

```sh
firmware/native-experiment/run-experiment.sh --native build-fw-native/tandem-fw-native --headless build-fw-native/platform_headless/tandem-headless --out out/native-experiment
python3 -I firmware/native-experiment/mutation-check.py --headless build-fw-native/platform_headless/tandem-headless --work out/mutants --jobs 4
```

**History** [V, NATIVE]. On 2026-12-20, before the keyboard change (#36), the suite gave 16 passes (including the negative control), 2 expected failures (N2 and the open question N3) and 1 informational result (the matrix, 6 of 12); the mutation check killed all 17 meaningful mutants; a recommended fix for N2 and N3 passed everything. Since #36 (2026-12-21) the two are required passes, and since 2026-12-22 the matrix too; a reader from before #36 fails all three ([below](#since-36-scenarios-12-and-13-are-required-passes)).

## Why

Before this experiment, the firmware's host tests covered its pure modules well [V: llvm-cov of `firmware/cardputer/host-tests` at `d60b536`]:

| Module | Lines covered |
|---|---|
| key_translator, sd_paths, loop_timing | 100% |
| sd_storage | 99.38% |
| status_report | 99.09% |
| tca8418 | 90.28% |
| All of these together | 97.95% |

`main.cpp`, `keyboard.cpp`, `screen.cpp`, `flash_guard.cpp` and `diag.cpp` were never compiled off the device. That is where the display-rotation bug of #28 lived: `setRotation(1)` in `main.cpp`.

## The rotation question

[V: M5GFX 0.3.1 source as installed by PlatformIO, identical to tag `504242a`]
- **Device panel.** `board_detect/m5/generated/esp32s3_board_data.hpp:959-990` gives the ADV's ST7789V2 a width of 135, a height of 240, offsets 52/40 and `rotation_offset = 1` (line 972). `board_detect/m5/esp32s3_construct.inl:289-296` applies it with `.with_rotation(specs::cardputer_adv::panel_st7789v2::rotation_offset, 0)`.
- **Rotation arithmetic.** `Panel_LCD::setRotation` computes `((r + offset_rotation) & 3)` (`lgfx/v1/panel/Panel_LCD.inl:133`).
- **SDL path.** It is the non-ESP `#else` branch of `M5GFX.cpp` (lines 1078-1297, `Panel_sdl` created at 1089). There a generic case shared by five boards (Station, StamPLC, Cardputer, Cardputer ADV, DinMeter; lines 1195-1205) sets `w = 240; h = 135; pnl_cfg.offset_rotation = 0; r = 0;`.

**The geometry check.** Taking the SDL panel's word for the device would be circular. The harness therefore includes the ADV's board data from the device path, and does two things with it:
- a `static_assert` that rotation 0 gives 240 × 135 on the device panel;
- a check, on every run, that the SDL panel's size equals the device panel's at all four rotations [V, NATIVE].

**What a native build can catch.** Natively, rotation 1 gives 135 × 240, as on the device:
- `firmware/cardputer/src` at `9e91c35`, before #28, built natively, reports a 135 × 240 display, and its snapshot shows the frame turned and clipped.
- The harness fails it ("display is 135x240").

**What it can't tell.** It cannot say which landscape rotation, 0 or 2, is upright on the device; #28 left that [HW]. The expected rotation is therefore a parameter (`--expect-rotation`, default 0). A mutant that sets rotation 2 fails only because of that pin, so it is not counted as a kill.

## What was built

| Piece | Lines (all / without blanks and comments) as first built, 2026-12-20 |
|---|---|
| `fakes/`: 10 headers (Arduino, SPI, SD, ESP-IDF, M5Unified, M5Cardputer) | 228 / 136 |
| `board/`: the virtual board and the file-call shim | 834 / 650 |
| `harness/run.cpp` | 580 / 505 |
| `CMakeLists.txt` | 122 / 84 |

The review fixes since then add 192 lines and remove 41 in those files.

**What is real:**
- The firmware's eight game-build sources, compiled with its own `-Wall -Wextra -Wshadow -Werror -fno-exceptions`.
- The engine.
- All of M5GFX, through its SDL panel.
- M5Cardputer's key table.

**Why M5Unified is not compiled.** Its PC build exists, but its I²C calls go to M5GFX's SDL I²C, which always fails (`lgfx/v1/platforms/sdl/common.inl:98-116`). It therefore cannot drive the keyboard controller, so a 52-line stand-in replaces it [V].

**Fidelity fixes after review** [V: Arduino-ESP32 3.3.12 sources in the pinned framework package]:
- **`digitalWrite` on a pin never given to `pinMode`** is ignored, as in `esp32-hal-gpio.c` (`__digitalWrite`, lines 172-187, which checks the peripheral manager). The classic `digitalWrite(5, HIGH)` before `pinMode` therefore leaves the latch at 0, and G5 pulses low when it becomes an output. The earlier stand-in accepted the write and hid that.
- **The USB serial port follows HWCDC.cpp.** With no host connected, `flushTXBuffer` drops the *oldest* queued bytes (lines 293-340, called from `write` at 547-549). With a host connected but not reading, a write that doesn't fit is refused whole: with the firmware's TX timeout of 0, `xRingbufferSend` gives up at once. Queued bytes now arrive when the host starts reading, and every delivered line must be whole.

## Results

[V: measured 2026-12-20 on an Apple silicon Mac, debug build]

| Scenario | Oracle and assertions | Result |
|---|---|---|
| Three walkthroughs (archivist, gardener, pilot) | The headless runner on the same card with the same keys: the final frame and the final contents of the slot files are byte-identical. `status_summary.py` finds no problem. Status lines stay within one per 10 s period plus boot and start | pass. 238 s, 221 s and 133 s of virtual time in about 200, 160 and 155 ms |
| The archivist across the 32-bit `millis()` wrap (start 7 s before it) | the same, including the status-line bound (25 lines) | pass |
| Backspace held 560 ms at a code prompt | three deletions (the press plus repeats at 450 and 520 ms), so the corrected code opens the cabinet as on the headless runner with three presses | pass |
| Backspace held 800 ms with 1 typed 555 ms into the hold (added 2026-12-22) | the 1 ends the repeat: three deletions, then 1, and play is identical to headless's three Backspaces and 1 | pass |
| Card pulled mid-game, then put back | warning-coloured pixels in the footer rows while pulled ("Saving failed!") and none at the end; one remount; final frame identical; newest save at the ending | pass |
| Both save slots unreadable (EIO) when the role is chosen again; the rest of the card reads | the error screen; slots left untouched; the retry resumes exactly where the headless runner resumes | pass |
| No card at boot, then inserted | the adapter's screen, then the library after Enter | pass |
| Crash-type reset | the notice waits for a key, then the game starts | pass |
| Keyboard faults: FIFO overflow, INT stuck low, 3 I²C failures | 1 overflow and 1 controller reset in the serial log; play identical to headless | pass |
| Overflow that loses the release of a Shift held from earlier | play identical to headless | pass |
| Overflow while Shift is pressed in the same batch | play identical to headless | **expected failure: finding N2** (a required pass since #36) |
| The same with the erratum's reading of the chip | the same | **expected failure: open question N3** (a required pass since #36) |
| The 3 overflow scenarios × 2 datasheet readings × CFG 0x00 or 0x03 at boot | how many play as headless (since 2026-12-22: as their scenario's own judged run, [below](#since-2026-12-22-the-overflow-matrix-is-a-required-check)) | info: 6 of 12 (12 of 12 with the recommended fix, and since #36); a required check since 2026-12-22 |
| No host connected / a host that stops reading, for a minute | status lines dropped whole and counted (`dropped=`); every line the host gets is whole (true against the model of HWCDC.cpp) | pass |
| Power cut while a save truncates its slot, then power on | slot 1 is torn (0 bytes); boot 2 resumes from slot 0 (seq 1, scene `stacks`), exactly as headless resumes from that card | pass |
| 24 devices in parallel, each its own process and card | all identical to headless | pass, about 0.45 s wall |
| Negative control: the firmware from before #28 | must fail the display check | fails, as it should |

**Runtime:**
- The whole suite takes about 6 s.
- A wall-clock limit per run (60 s by default) ends a firmware loop that stops calling `delay()`. The mutation check also has a 600 s backstop per run.
- Without SDL the binary needs no window. Run against SDL's event loop under `SDL_VIDEODRIVER=dummy`, the pilot walkthrough is still byte-identical (133 s virtual in 36 s wall).

**Coverage of the firmware by the suite** [V: llvm-cov, Apple LLVM 21.0.0]:

| File | Lines | Branches |
|---|---|---|
| `main.cpp` | 85.80% | 68.57% |
| `keyboard.cpp` | 100% | 100% |
| `screen.cpp` | 61.70% (`showText` is diagnostics-only) | 14.29% |
| `key_translator.cpp` | 84.44% | 75.00% |
| `tca8418.cpp` | 84.72% | 63.46% |
| All eight files | 82.48% | 67.10% |

The pure modules are covered better by their host tests. The command is in the [harness README](../../firmware/native-experiment/README.md#coverage).

## Targeted mutation check

[V: `mutation-check.py`, 2026-12-20] The check applied each mutant to a scratch copy of `firmware/cardputer/src` and ran every scenario. All 17 meaningful mutants were killed:

| Mutant | Killed by |
|---|---|
| M1: radio NSS latch not set before G5 becomes an output | every scenario (G5 driven low) |
| M2: `SPI.begin` moved before the radio is deselected | every scenario |
| X1: `digitalWrite(5, HIGH)` instead of the latch, before `pinMode` | every scenario (the write is ignored, so G5 pulses low) |
| M3: `setRotation(1)` | every scenario |
| M5: remount without `SD.end()` | card-pull (stale mount) |
| M6: `SD.begin(..., format_if_empty = true)` | every scenario |
| M7: No-SD-card screen retries on the wrong keys | no-card |
| M8: a panic reset no longer waits for a key | panic-notice |
| M9: a host byte no longer asks for a status line | both serial-host scenarios |
| M10: frame pacing inverted | the walkthroughs and most others |
| M11: status lines report the display size swapped | the walkthroughs (`status_summary.py`) |
| M12: overflow no longer forgets keys held before it | overflow-after-modifier |
| M13: INT line never seen asserted | keyboard-faults |
| M14: frame pushed as byte-swapped RGB565 | every frame comparison |
| X2: no auto-repeat | hold-backspace |
| FW3 (2026-12-22): another key no longer ends a held key's repeat | repeat-ended-by-key |
| FW5 (2026-12-22, #36's reader only): INT_STAT cleared only of its overflow bit | the overflow matrix (its CFG 0x03 runs reset the controller after every burst) |
| X4: status period not wrap-safe (a line on every pass after the wrap) | wrap-archivist (status-line bound) |
| X6: a save that fails to read reported as no save | save-read-error |

**The other four mutants are not counted as kills:**
- **M4 `setRotation(2)`, pinned.** It fails only because rotation 0 is taken as upright.
- **M15 key ids as `x * 14 + y`, equivalent.** The ids stay unique (x < 14, y < 4).
- **M16 SD clock 80 MHz, outside the model.** It is electrical.
- **X7 `SdStorage::read` without its unmounted guard, unreachable natively.** While the card is unmounted, choosing a role reads the content first and fails there, so no save read happens. The host tests kill it: 2 failing cases in `test_sd_storage.cpp` [V, HOST].

**Candidate fixes:**
- **FIX-N2** (forget held keys after the batch) turns N2's expected failure into a pass, breaks nothing, and brings the matrix to 8 of 12.
- **FIX-REC** (below) turns both expected failures into passes, breaks nothing, and brings the matrix to 12 of 12.

**Against the fixed keyboard reader** [V: `mutation-check.py --fw-src`, 2026-12-20, on the candidate fix that #36 later merged]. The script detects the version and applies M12 and M15 in the fix's form (in `applyKeyBatch`). The baseline gives both findings as passing (then reported as xpass) and the matrix 12 of 12. In place of the candidate fixes, two mutants undo the fix:
- **REV-N2** forgets held keys before the batch again. N2's scenario fails again (then reported as an expected failure), and the matrix drops to 8 of 12.
- **REV-REC** stops counting a full FIFO as an overflow. N3's model fails again (the same).

All 19 meaningful mutants were killed; M4, M15, M16 and X7 behaved as above.

**2026-12-22** [V: `mutation-check.py --jobs 4`, NATIVE], with FW3 and FW5 added and the matrix a required check: on the reader from before #36 (`d60b536`), 22 mutants, all 18 meaningful ones killed; FIX-REC also brings the matrix to 12 of 12. With #36's reader (`cf670a9`), 25 mutants, all 21 meaningful ones killed; REV-N2 and REV-REC each also fail the matrix, and FW5 fails nothing else. Every run: M4 pinned, M15, M16 and X7 survived as expected. Before it builds anything the check tests that each mutant's original text occurs exactly once in the sources (exit 2 with the list if not); the registered harness tests run the same check on the tree's own sources.

## Findings

### N1: clang host-build warning, not a device bug

`kDiagSavesRoot` (`main.cpp:81`) is used only when `TANDEM_DIAG` is set, so clang's `-Wunused-const-variable` fires under `-Werror` in the native build. The pinned xtensa GCC 14.2.0 builds `main.cpp` cleanly with the firmware's flags [V: `pio run -e cardputer`, 2026-12-20]. GCC enables this warning for C++ only at `-Wunused-const-variable=2` [S: GCC manual]. The harness adds `-Wno-unused-const-variable`. If the native build were adopted, moving the constant inside `#if TANDEM_DIAG` would remove the need.

### N2: an overflow can leave a key held

Status: [V, SRC + NATIVE; HW]. Reported as issue #35. No longer reproduced natively at upstream `cf670a9`, which merged the overflow change as #36 (below). The device is still [HW].

**The cause, before #36:**
- `Keyboard::poll` forgets held keys (`keyboard.cpp:48-53`) *before* applying the drained events (`:56`).
- CFG resets to 0: the datasheet's "default value in all registers is 0" (§8.6.2). With `OVR_FLOW_M = 0`, the chip keeps the oldest 10 events and loses newer ones (Tables 6 and 7). Neither this firmware nor M5Cardputer's reader sets `OVR_FLOW_M`.
- So a press inside an overflowing batch survives while its release is lost, and the key stays held.

**What the player sees** [I, from `key_translator.cpp`]:
- A latched Ctrl, Alt or Opt makes every key do nothing (`:63`) until it is tapped.
- A latched Fn makes letters do nothing.
- A latched Backspace or arrow auto-repeats (`:82`, `:98`) and can wipe a typed answer.

**Severity:** low to medium. Tapping the stuck key, or any other key for a repeat, recovers without a reboot.

### N3: the overflow flag may not be raised (open datasheet question)

**The firmware's dependency, before #36, is confirmed** [V, SRC]:
- Overflow detection uses only INT_STAT bit 3 (`tca8418.cpp:40`).
- `kConfig` is never written.

**Whether the chip behaves that way is uncertain** [?; HW]:
- The datasheet's §8.3.1.4 says a full FIFO sets `OVR_FLOW_INT`.
- Its erratum (§8.6.4.1) says that "for overflow to be enabled, both Bit_3 and Bit_5 ... must be set High. If only Bit_3 set high, no overflow interrupt is generated." It literally rules only on bit 3 without bit 5, so the CFG = 0 case is ambiguous.
- Under the strict reading (`--tca-overflow-needs-cfg`), the firmware never sees an overflow, and a key whose release was lost stays held.

**Withdrawn: the earlier suggestion to write CFG = 0x28 (`OVR_FLOW_M | OVR_FLOW_IEN`).** Review showed why it is unsafe:
- **CFG survives an ESP32 reset.** The TCA8418 resets only at power-on or through its RESET pin (§8.4.1) [V datasheet; how the ADV wires RESET is [?]].
- **The next app inherits it.** M5Cardputer's reader ORs 0x03 into CFG (`Adafruit_TCA8418::enableInterrupts`, giving 0x2B) and clears only K_INT (`TCA8418KeyboardReader::update` writes 1 to INT_STAT) [V: M5Cardputer `2d4fa66`]. The review reports the same of Launcher 3.1.0 [S].
- **That app can lose its keyboard.** After any overflow, `OVR_FLOW_IEN` would hold INT low. An app using that edge-triggered reader would lose its keyboard until power-off [I].

### The recommended fix (FIX-REC)

- Count an overflow when `OVR_FLOW_INT` is set *or* the FIFO is full (`count >= 10`).
- Forget held keys *after* applying the batch.
- Write no CFG.

**Native results:**
- The full suite passes, and both expected failures pass.
- All 12 combinations of the 3 overflow scenarios × both datasheet readings × CFG 0x00/0x03 at boot play as headless.

**The cost:** the only false positive is exactly 10 queued events with nothing lost. Held keys are then forgotten and count again from their next press.

It was prepared as a separate candidate on `d60b536` and merged upstream, revised after review, as #36. The candidate's results:
- **HOST:** three new host tests fail on the old code and pass with the fix; the firmware's host tests pass, 88 of 88 cases.
- **NATIVE:** this suite built from that tree gives 15 passes, both expected failures pass, and the matrix is 12 of 12.
- **Build:** the `cardputer` image grows by 8 bytes of flash (714,907 to 714,915; `firmware.bin` stays at 740,080 bytes) [V: `pio run -e cardputer`, xtensa GCC 14.2.0].
- **Device:** [HW].

### Since #36: scenarios 12 and 13 are required passes

#36 merged the overflow change upstream (`cf670a9`, 2026-12-21), a revised form of the recommended fix. There N2's scenario (12) and N3's model (13) pass natively, and the overflow matrix is 12 of 12. Whether the chip behaves as either datasheet reading says stays [?; HW].

**Plain checks of the binary.** 12 and 13 guard #36's change. Each passes only with exit 0, events the board lost (the key script really overflowed the FIFO) and play identical to headless; anything else is a fail and the suite exits 1. Only a reference image the oracle couldn't make is an error. `run-experiment.sh` reads no firmware source to judge them.

**History, before #36** [V, NATIVE]. On `d60b536` and `c39daaf` both were expected failures (xfail) and the matrix 6 of 12. From 2026-12-21 the script told the keyboard reader's version by exact text in its own tree's sources (`mutation-check.py`'s anchors): xfail without #36's change, pass or fail with it, error when the text matched neither. So an old reader brought back read as an expected failure, not a failure, and a reformat of the keyboard sources made both an error. The plain judgement replaced it.

**Bringing the older reader back** [V, NATIVE and HOST, 2026-12-21]. Throwaway commits on `cf670a9`, never published, each with this harness: its scenarios on each one's `tandem-fw-native`, and the firmware's own host tests (`firmware/cardputer/host-tests`, 103 doctest cases at `cf670a9`):

| The keyboard reader on `cf670a9` | 12 (N2) | 13 (N3) | Matrix (by frame) | Suite exit | Firmware host tests |
|---|---|---|---|---|---|
| as #36 left it | pass | pass | 12 of 12 | 0 | all pass |
| both of #36's reader changes undone in place: held keys forgotten before the batch, an overflow only when the chip flags it | fail | fail | 6 of 12 | 1 | 10 cases fail |
| `firmware/cardputer/src` as before #36, host tests as they are | fail | fail | 6 of 12 | 1 | don't compile (`applyKeyBatch`, `kKeyColumns` gone) |
| all of #36 reverted (sources, host tests, docs) | fail | fail | 6 of 12 | 1 | pass: the 85 cases from before #36 |
| only the batch order undone | fail | pass | 8 of 12 | 1 | 7 cases fail |
| only the full-FIFO rule undone | pass | fail | 8 of 12 | 1 | 6 cases fail |

No row gives an expected failure, a skip or an error. Among the scenarios, 12 alone catches the batch order and 13 alone the full-FIFO rule (and, since 2026-12-22, the matrix both: [below](#since-2026-12-22-the-overflow-matrix-is-a-required-check)). Only the scenarios catch a full revert, which takes the host tests' new cases with it. The fail detail names the finding, for example "16 events lost and play differs from headless: a key stayed held (N2)".

**The events-lost condition is needed.** With both overflow key scripts cut to a burst of 2 (6 events, nothing lost), the reader with both changes undone passes 12 and 13 when the condition is removed; with it, both fail ("0 events lost"), with #36's reader too [V, NATIVE, 2026-12-21].

To reproduce the source-revert rows without a commit: in a tree with #36, build `tandem-fw-native` from `c39daaf`'s sources (`git archive c39daaf firmware/cardputer/src`, then `-DFW_SRC_DIR`, as for the pre-#28 control under "Provenance and reproduction") and run this tree's script on it: 12, 13 and the matrix fail.

### Since 2026-12-22: the overflow matrix is a required check

Until then the matrix was informational and compared final frames only. A firmware that clears only INT_STAT's overflow bit (FW5) resets the controller after every burst in the CFG 0x03 runs (7 resets where keyboard-faults has 1), with identical frames, so it read 12 of 12. Now each of the 12 runs must play as its scenario's own judged run: exit 0, the final frame identical to headless, and the same controller resets, overflows and lost events as the scenario's own run. Anything else fails the suite, and the detail names the runs, for example "6/12 overflow runs play as their scenarios; not: keyboard-faults-datasheet-03: resets 7, its scenario 1; …". [V, NATIVE, 2026-12-22]

With the reader from before #36 the matrix gives 4 of 12 (6 of 12 by frames alone): under the erratum reading keyboard-faults sees no overflow where its own run sees one. Bringing the older reader back on `cf670a9`, as in the table above, gives a matrix of 4 of 12 for both changes undone in place, for the sources before #36 and for the full revert; 8 of 12 with only the batch order undone and 6 of 12 with only the full-FIFO rule undone. Each fails the suite. [V, NATIVE, 2026-12-22]

### Idle loop allocations

All scenarios measured 12 s of idle passes after the script: 0 firmware allocations [V, NATIVE].

## Limits

- **Timing.** Computation takes no virtual time, so frame and save durations are not reproduced. Native runs say nothing about timing, stack depth, the ESP-IDF heap or its fragmentation.
- **The key path can't catch mapping errors.** The harness presses keys through a hand-written inverse of `decodeKeyEvent`, and finds chords in the same `_key_value_map` the firmware reads. A mistake both share is invisible.
- **What is not modelled.** The SPI bus and SD protocol (a pull fails at once, with no SPI timeouts), FAT, the panel controller, power, brownout and the radio. "G5 is never driven low" covers only the firmware's own calls.
- **TCA8418:**
  - I²C faults are atomic. A transfer never fails partway through a FIFO drain, and the chip never pops an event while the ESP32 side sees a failure. That case would lose a release with no overflow flag.
  - `@int-stuck` releases INT itself.
  - A boot carries over only CFG (`--tca-cfg`), not the FIFO or the other registers.
  - Under the erratum reading, the keyboard-faults scenario plays identically with 0 overflows seen, so it does not tell the readings apart.
- **SD:** the power cut happens only right after a save's truncating open.
- **Serial:** HWCDC's drop-oldest policy is modelled as exact. The real ring can free less when its data wraps, and then drop the new write.
- **Display:** the SDL panel can show that the frame is turned or clipped. It cannot show colour accuracy or which landscape rotation is upright.
- **Scope of the stand-ins:** they cover exactly what this firmware calls.

## Provenance and reproduction

**Versions:**
- Tandem `d60b536` plus this experiment's commits. The pre-#28 firmware is `9e91c35`.
- M5GFX 0.3.1, M5Cardputer at `2d4fa6646e4e5b47e0af96214b003aa7b15b8d81` and Arduino-ESP32 3.3.12 (`framework-arduinoespressif32 @ 4.30312.261116`), from PlatformIO Core 6.2.0.
- Apple clang 21.0.0 (clang-2100.3.34.2), CMake 4.5.1, SDL2 2.32.74 (sdl2-compat), macOS 26.7.3 on arm64.

**Datasheet:** TI TCA8418 datasheet SCPS215G (September 2009, revised June 2018), <https://www.ti.com/lit/ds/symlink/tca8418.pdf>. Fetched 2026-12-20; the PDF's SHA-256 is `fdd74a30911f0a92a592be42f5f040600ce41609a1ce5d87b287ce435df6a944`.

**Reproduction:** the build, suite, mutation and coverage commands are in the [harness README](../../firmware/native-experiment/README.md). To reproduce the pre-#28 control:

```sh
mkdir -p build-prefix-src && git archive 9e91c35 firmware/cardputer/src | tar -x -C build-prefix-src
cmake -S firmware/native-experiment -B build-fw-native-prefix -DFW_SRC_DIR="$PWD/build-prefix-src/firmware/cardputer/src"
cmake --build build-fw-native-prefix -j
firmware/native-experiment/run-experiment.sh --native build-fw-native/tandem-fw-native \
  --headless build-fw-native/platform_headless/tandem-headless --out out/native-experiment \
  --prefix-native build-fw-native-prefix/tandem-fw-native
```

# Native firmware harness

This folder compiles the Cardputer firmware's own sources (`firmware/cardputer/src`, unchanged) for the host, runs them on a virtual Cardputer ADV, and judges them against tandem-headless. Every result is HOST or NATIVE evidence: the firmware's logic against a model of the board, never the device. Nothing here opens a serial port, flashes anything or writes outside the folders you pass it.

## Start here

**1. Which commit is real.** `main`. The harness, its scenarios and the firmware it tests live in the same tree, so a firmware change and the check it needs land in one pull request.

**2. One command for green or red.** After the [Build](#build): `ctest --test-dir build-fw-native --output-on-failure`. Every registered check is judged by its own suite's oracle ([Tests and CI](#tests-and-ci)). Exit 0: all passed.

**3. What red means, and changing an expectation.** A failed test names the suite; its output names the case: a scenario or case that fails or errs (its oracle disagrees, or nothing could be judged), or a unit test. Fix the firmware, or show the check was wrong and change it. An expectation (a scenario's verdict, an expected value, a tolerance) changes in a commit of its own whose message says why, named in the pull request. A pull request that changes firmware and an expectation together says why, case by case.
Before merging a change to a check, run the suites' negative controls on both backends ([evidence/README.md](evidence/README.md)) and, for keyboard or save changes, the [mutation check](#targeted-mutation-check): a check that can't fail proves nothing.

**4. Rebuilding the toolchain from nothing.** PlatformIO Core as the [firmware README](../cardputer/README.md#build) sets it up (uv, a hashed requirements file), plus SDL2's development files, CMake 3.21 or newer, a compiler [Build](#build) lists and Python 3.9 or newer. Then [Build](#build). The library install needs the network (M5Cardputer is a Git URL).

**5. What is not here, and when to reconsider.**
- **The test build on a device**: waits for a designated test device and the owner ([test-build.md](../../docs/research/test-build.md)).
- **Sustained-play workloads and a comparison of results against an accepted baseline**: not adopted. Reconsider once the native checks have run in CI for some weeks, and with a failure they would have caught that these checks didn't.

## Working on the harness

- **Each level shows something else.** HOST (engine CTest, firmware host tests, `scripts/test_*.py`, the suites' unit tests): the engine, the pure modules and the scripts on synthetic input. NATIVE (scenarios, stage C, mutation checks): the firmware's own sources against the model, including card pulls, power cuts during saves, keyboard-controller faults and the test protocol through resets. Neither shows timing, the real heap, SPI, SD, FAT, the TCA8418 chip or which rotation is upright: all [HW]. A result from the test build on a device (HW-INST) is not release evidence.
- **Build records.** After every link, each native binary and the tree's tandem-headless (and, with stage C, its oracle) get `<binary>.sources`: the binary's SHA-256 and every source file's as built (`harness/build_record.cmake`). The firmware binaries' records also name `firmware/cardputer/platformio.ini`, which pins the libraries, each library's install metadata (`library.json`, `library.properties`, `.piopm`) and M5Cardputer's sources (its key table), so a pin bump or another install of a library refuses the old binaries. The runners refuse a binary that doesn't match its record (exit 3), tandem-headless included: it compiles the cards and makes the references, so a stale one would let a suite pass on cards the tree can't make. A tandem-headless without a record is refused too: upstream's own build of it (`build/platform/headless/`), or one built with `--target tandem-headless` alone (the record is written when the folder is built). Use `build-fw-native/platform_headless/tandem-headless`. make goes by modification times, so a file put back with an older time (a restored copy, `cp -p`, `tar -x`) isn't compiled again. Every build of the folder, whatever its target (one target alone, a library, a build that fails), first runs `tandem-build-stamp`, which carries what each recorded file was when compiled from build to build. A file changed without a newer time than the last build and its objects, or changed while a build ran, is not known as built: the build warns, and the runners refuse every binary built with it. Touch the file and build again, or `cmake --build <folder> --clean-first` (a clean build drops the records and the stamp's state). `--no-build-record` is for wrapper scripts; the results then say `not checked`. Not covered: an edit inside an installed library other than M5Cardputer's sources that leaves its install metadata as it was, a file changed and changed back within one build, and objects or state given older times by hand; the full list is in `harness/build_record.cmake`'s header and in [native-stage-c.md](../../docs/research/native-stage-c.md), "Build records".
- **When the firmware changes:** a new Arduino or M5Unified call fails the native build until `fakes/` covers it. `mutation-check.py`'s mutants are exact text edits of the firmware sources: an edit to a mutated line fails `native_harness_unit_tests` (`tests/test_mutation_check.py` checks every mutant's text against the tree), and the check itself exits 2 naming the mutant before it builds anything. Update the mutant's text.
  So do stage C's deliberate faults (`stage-c/mutation_check.py`): a unit test in `native_stage_c_unit_tests` fails as soon as one's text has gone, and the check exits 2 naming each before it builds anything. The controls in `evidence/` pick fault points by command count, so a suite's new command can move them.
- **Not refused:** `pio run -t erase` and `-t monitor`, in any env, `cardputer-test` included. Only uploads are.
- **macOS sleep** stops `time.monotonic()`; keep long runs awake (`caffeinate -i`).

## What is real and what is modelled

Real: `main.cpp`, `keyboard.cpp`, `screen.cpp`, `tca8418.cpp`, `key_translator.cpp`, `sd_storage.cpp`, `sd_paths.cpp` and `status_report.cpp`, compiled with the firmware's warning flags; the engine; M5GFX 0.3.1 through its SDL panel; M5Cardputer's key table. Not compiled: `flash_guard.cpp` (it wraps ESP-IDF flash calls) and `diag.cpp`. M5Unified, Arduino, `SPI`, `SD` and the ESP-IDF calls are header-only stand-ins in `fakes/`, implemented by the board.

`board/` models the TCA8418 keyboard controller on I²C (registers, the 10-event FIFO, overflow under both readings of the datasheet's erratum, INT, CFG at boot), GPIO with Arduino's `digitalWrite` rule and a check on the radio's chip select (G5), the SD card on a host folder (pulls, stale mounts, unreadable saves, a power cut during a save), the USB serial port under HWCDC.cpp's two full-buffer policies, a virtual clock whose `millis()` wraps at 32 bits, injectable reset reasons and a counted heap. The firmware's POSIX file calls bind at link time to `board/native_vfs.cpp`, which maps `/sd/...` onto the card folder.

## Build

You need SDL2's development files, CMake 3.21 or newer (for `ctest --output-junit`), Python 3.9 or newer and the firmware's pinned libraries. Compilers: verified with Apple clang 21 on macOS; CI's native job builds with GCC 15.2 on Ubuntu 26.04. GCC 12.2 can't build the engine (`engine/src/loader.cpp` line 152, a `constexpr std::initializer_list`). Set up PlatformIO Core as the [firmware README](../cardputer/README.md#build) describes, then install the libraries as CI does, from the repository root: `--skip-dependencies` installs the same pinned libraries without the toolchains and the framework, which the native build doesn't use (about 50 MB of packages instead of over 4 GB [V, 2026-12-21]).

```sh
cd firmware/cardputer
PLATFORMIO_CORE_DIR="$PWD/../../.cache/platformio" PLATFORMIO_SETTING_ENABLE_TELEMETRY=no ../../.cache/pio-venv/bin/pio pkg install -e cardputer --skip-dependencies
cd ../..
cmake -S firmware/native-experiment -B build-fw-native -DCMAKE_BUILD_TYPE=Debug
cmake --build build-fw-native -j 4
```

`build-fw-native` holds every binary the [tests](#tests-and-ci) run: `tandem-fw-native` (the game build), `tandem-fw-native-test` (the test build, `env:cardputer-test`, built when the tree has `src/test_hooks/`; its serial port on stdin/stdout, [native-test-build.md](../../docs/research/native-test-build.md)), their `-d2` twins, which read compiled role packages as `env:cardputer-d2` does (off with `-DNATIVE_D2=OFF`), and `tandem-headless` (`platform_headless/`, with its build record), built from the same engine: the reference the runs are judged against and the compiler of their cards.
Also the stage C oracle (`stage-c-oracle/tandem-stagec-oracle`). The evidence controls (`evidence/run_controls.py`) and stage C's mutation check use a second build of it in `build-stagec-oracle/`: `cmake -S firmware/native-experiment/stage-c/oracle -B build-stagec-oracle && cmake --build build-stagec-oracle -j 4`.
Options: `-DFW_SRC_DIR=<dir>` builds another firmware tree (an older commit's `firmware/cardputer/src` from `git archive`, say), `-DNATIVE_COVERAGE=ON` instruments it for llvm-cov, `-DM5_LIBDEPS_DIR=<dir>` takes the libraries from elsewhere.

## Run

One boot:

```sh
mkdir -p out/card/tandem/adventures && cp -R content/example content/lighthouse out/card/tandem/adventures/
build-fw-native/tandem-fw-native --sd out/card --keys-file firmware/native-experiment/scenarios/archivist.keys --serial-log out/serial.log --snap-dir out/snaps > out/report.json
```

It writes a JSON report (`"version": 1`) on stdout, the serial lines in virtual time (the format `scripts/status_summary.py` reads), PNG snapshots and the card. Exit: 0 every check passed, 1 a check failed, 2 usage, 4 the firmware stopped making progress (`--wall-timeout-ms`, 60 s by default), 77 a scripted power cut, 78 `esp_restart()`. Every run checks the 240 × 135 display, the SDL panel against the ADV's board data at every rotation, the frame unrotated (rotation 0 taken as upright), G5 never driven low by the firmware, no formatting, no path escaping the card, no key from a disabled matrix position, whole serial lines, and no allocation on idle passes over an unchanging screen. Key scripts use the headless runner's syntax ([platform/headless/README.md](../../platform/headless/README.md)); lines starting `@` are board actions, which `--help` lists.

### Scenarios

Each is judged against headless (final frame and slot files byte-identical) or against assertions on the serial lines, snapshots and files:

```sh
firmware/native-experiment/run-experiment.sh --native build-fw-native/tandem-fw-native --headless build-fw-native/platform_headless/tandem-headless --out out/native-experiment
```

Results are `pass`, `fail` and `error` (nothing judged: a reference image couldn't be made). `info` (reported, not judged), `xfail` (a known finding still reproduces) and `xpass` (it no longer does: update the scenario) are kept for findings; no scenario uses them now. It exits 1 on any `fail`, `xpass` or `error`. Scenarios 12 and 13 were findings N2 and N3 of the keyboard reader until the overflow change (#36, issue #35; [native-firmware.md](../../docs/research/native-firmware.md#findings)). They are required passes that guard that change: each needs exit 0, events the board lost (the scenario really overflowed the controller's FIFO) and play identical to headless. A build with the reader from before #36 fails them, so the suite exits 1. The overflow matrix (14) is required too: the three overflow scenarios under both datasheet readings, with CFG 0x00 or 0x03 at boot, and each of the 12 runs must play as its scenario's own judged run (exit 0, the final frame identical to headless, the same controller resets, overflows and lost events); the fail detail names the runs that don't. Scenario 5b holds Backspace and types another key within the hold (`@hold-press`): the other key must end the repeat. The script judges the binary alone and reads no firmware source. `--instances N` (at least 1) sets the parallel-devices scenario's count. `--prefix-native` adds an older build expected to fail as a negative control.

### Stage C

Stage C runs hardware stage C's loads, switches, saves, power cycles and resumes, with their faults, against the test build ([native-stage-c.md](../../docs/research/native-stage-c.md); the compiled-package build with `--backend d2`, [native-d2.md](../../docs/research/native-d2.md)). Stage C fast, on the TOML build:

```sh
python3 -I -B firmware/native-experiment/stage-c/stagec.py run --native build-fw-native/tandem-fw-native-test --headless build-fw-native/platform_headless/tandem-headless --oracle build-fw-native/stage-c-oracle/tandem-stagec-oracle --content content --seed 20261220 --out "$PWD/out/stage-c"
```

The test build itself, its protocol and its release separation: [test-build.md](../../docs/research/test-build.md); natively: [native-test-build.md](../../docs/research/native-test-build.md).

### Targeted mutation check

On demand, never in CI. `mutation-check.py` copies `firmware/cardputer/src`, applies one mutant at a time, rebuilds and runs every scenario, and reports each against its expected outcome. It tells which keyboard reader the sources have, from before #36 or with it, and mutates that form; `--fw-src DIR` mutates another tree's copy. The unmutated copy must fail scenarios 12 and 13 and the overflow matrix with the reader from before #36 and pass them with #36's. Each mutant is an exact text edit: before it builds anything, the check tests that every mutant's original text occurs exactly once, and exits 2 with the list if not; `native_harness_unit_tests` runs the same test on the tree's own sources. `--jobs N` bounds its builds. It never modifies the real sources ([native-firmware.md](../../docs/research/native-firmware.md#targeted-mutation-check)):

```sh
python3 -I firmware/native-experiment/mutation-check.py --headless build-fw-native/platform_headless/tandem-headless --work out/mutants
```

### Coverage

On Linux, use `llvm-profdata` and `llvm-cov` from the compiler's LLVM.

```sh
cmake -S firmware/native-experiment -B build-fw-native-cov -DCMAKE_BUILD_TYPE=Debug -DNATIVE_COVERAGE=ON
cmake --build build-fw-native-cov -j 4
mkdir -p out/profiles
LLVM_PROFILE_FILE="$PWD/out/profiles/%p-%m.profraw" firmware/native-experiment/run-experiment.sh --native build-fw-native-cov/tandem-fw-native --headless build-fw-native/platform_headless/tandem-headless --out "$PWD/out/cov-suite" --instances 3
xcrun llvm-profdata merge -sparse out/profiles/*.profraw -o out/profiles/merged.profdata
xcrun llvm-cov report build-fw-native-cov/tandem-fw-native -instr-profile=out/profiles/merged.profdata -show-region-summary=false firmware/cardputer/src/{main,keyboard,screen,tca8418,key_translator,sd_storage,sd_paths,status_report}.cpp
```

## Tests and CI

After the [Build](#build), `ctest --test-dir build-fw-native` runs the default native checks, each judged by its suite's own oracle:

| CTest test | What it runs | Seconds [V, Apple clang, 2026-12-21] |
|---|---|---|
| `native_scenarios` | `run-experiment.sh`: every scenario against tandem-headless | 6 |
| `native_harness_unit_tests` | the unit tests in `tests/`, with the built binaries | 40 |
| `native_stage_c_unit_tests` | the unit tests in `stage-c/tests` | about 20 (19–24 on 2026-12-22; 18.6 in CI) |
| `native_stage_c_toml` | stage C fast on the TOML test build | 19 |
| `native_stage_c_d2` | stage C fast on the compiled-content (D2) test build, with its controls | 52 |

- A unit-test run that skips a test or has an expected failure fails its CTest test, as Tandem's CI gate fails a skipped test. Each suite writes into `build-fw-native/test-out/<test>/`, emptied when its test starts.
- Stage C runs serially: its fault cases time real waits. With the test build, a missing `stage-c/oracle/` stops the configure rather than dropping these two tests.
- Not registered, on purpose: the mutation checks, the suites' negative controls and stage C deep. Run them on demand, before changing a check.
- **CI:** the `native firmware tests (Linux, GCC)` job in `.github/workflows/firmware.yml` runs these whenever the firmware build runs, and also when a change touches only adventure content (`content/`, which the scenarios and stage C play) or this harness, neither of which the firmware build reads. It is informational: the `firmware gate` doesn't need it, so it never blocks a merge, until the owner decides otherwise. A CTest test runs a whole suite and nothing selects single cases, so a nondeterministic failure takes that whole test out of CI until it is fixed: `ctest -E <name>` in the job and its `--require` dropped, in the same change, with a tracking issue. It builds no firmware image and installs only the pinned libraries (`pio pkg install -e cardputer --skip-dependencies`, the same libraries without the toolchains), so it uses no PlatformIO cache; its build folder isn't cached either. Locally, as the job runs it, from the repository root after the library install of [Build](#build):

```sh
cmake -S firmware/native-experiment -B build-fw-native -DCMAKE_BUILD_TYPE=Debug
cmake --build build-fw-native -j 4
ctest --test-dir build-fw-native --output-on-failure --no-tests=error --test-output-size-passed 1048576 --test-output-size-failed 1048576 --output-junit ctest-junit.xml
python3 -I .github/scripts/junit_gate.py build-fw-native/ctest-junit.xml --require native_scenarios --require native_harness_unit_tests --require native_stage_c_unit_tests --require native_stage_c_toml --require native_stage_c_d2
```

## Layout

| Path | What |
|---|---|
| `CMakeLists.txt`, `fakes/`, `board/` | the project and its tests, the stand-in headers, the virtual board and the file-call shim |
| `harness/run.cpp` | `tandem-fw-native`: options, key scripts, board actions, snapshots, checks, report |
| `harness/bridge.cpp`, `harness/test_build_seams.cpp` | the test builds: the serial bridge and pacing, and the test build's `--wrap` seams done natively |
| `harness/build_record.cmake`, `stage-c/build_record.py` | build records, and their check |
| `scenarios/`, `run-experiment.sh`, `mutation-check.py` | key scripts for the reference adventures, the scenario suite, the mutation check |
| `stage-c/` | native stage C, with its oracle, fault proxy, protocol client and on-demand mutation check |
| `evidence/` | negative controls for the suites |
| `tests/` | tests of the scripts above, and of the serial fake's `print` overloads |

## Limits

Not modelled: timing (computation takes no virtual time), the SPI bus, the SD protocol, FAT, the panel controller, power and the radio. The key path can't catch a mapping error the harness and the firmware share. The TCA8418 model's I²C faults are atomic, and a boot keeps only its CFG. Heap counts cover the firmware's `new` and `delete` only. The full list: [native-firmware.md](../../docs/research/native-firmware.md#limits).

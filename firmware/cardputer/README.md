# Cardputer ADV firmware

Standalone firmware that runs the tandem-adventure engine on the M5Stack Cardputer ADV. It is a thin backend: it presents the engine's 240 × 135 frame, turns key presses into `KeyEvent`s, gives the engine SD-card storage and runs the tick loop. Evidence, sizes and decisions: [docs/research/embedded-platform.md](../../docs/research/embedded-platform.md). Keyboard: [docs/keyboard.md](../../docs/keyboard.md).

| State | |
|---|---|
| Implemented | yes, with the real engine (it compiles for the device since `6f7c4bc`, which renamed the engine helper `quoted()`; see the research doc) |
| Automatically validated | builds, host tests, image check, reproducible builds; the hardware-session tools against a fake esptool, a fake `diskutil`, scratch card folders and synthetic logs |
| Hardware-validated | **no**: see [docs/hardware-validation-plan.md](../../docs/hardware-validation-plan.md) |

Building never touches a device. Uploading, monitoring or anything else that opens a serial port needs the owner's approval each time.

## Layout

```text
platformio.ini        pinned platform, packages, libraries; four release
                      environments and the opt-in test build
src/main.cpp          setup, loop, error and notice screens, SD mount, radio NSS
src/keyboard.*        polls the keyboard controller, delivers KeyEvents
src/tca8418.*         keyboard controller: decode, drain, recover (pure C++, host-tested)
src/key_translator.*  keys -> KeyEvent (pure C++, host-tested)
src/loop_timing.hpp   tick deltas (host-tested)
src/sd_paths.*        SD path rules (pure C++, host-tested)
src/sd_storage.*      tandem::Storage over the ESP-IDF VFS (FatFs), on one shared SdCard (host-tested)
src/screen.*          frame present and text screens (M5GFX)
src/flash_guard.*     keeps the firmware from writing the flash or formatting the card
src/status_report.*   status lines: heap, stack, frame timing (pure C++, host-tested)
src/diag.*            diagnostics build only (SD self-test, key display)
src/version.hpp       firmware version string
src/test_hooks/       test build only: serial test protocol (pure C++,
                      host-tested) and its device glue; never in a release
                      image (docs/research/test-build.md)
scripts/              build hooks: engine guard, reproducibility, version,
                      image check and audit; for hardware sessions:
                      device_gate.py (wrong-device gate), factory_backup.py
                      (the verified factory backup every flash write
                      requires), card_check.py (binds the SD erase to the
                      card the owner inserted), card_manifest.py (SHA-256
                      manifest of the card: what the device changed) and
                      status_summary.py (summarises the status lines)
host-tests/           doctest tests for the pure C++ parts
```

## Requirements

- macOS or Linux with `git` and [uv](https://docs.astral.sh/uv/) (tested with uv 0.13.10 on macOS, Apple silicon).
- Network access for the first build. PlatformIO downloads about 5.4 GB of packages into `.cache/platformio` (git-ignored) and the libraries into `firmware/cardputer/.pio`.
- Nothing is installed system-wide. PlatformIO Core lives in a venv under `.cache/`.

## Build

Run from the repository root. The commands are zsh- and bash-safe. They use the default layout, the toolchain in this checkout's `.cache/`; if it is installed in another checkout, use that folder (`$TOOLS` below) wherever a command says `.cache`.

One-time setup of PlatformIO Core 6.2.0:

```sh
uv venv --python 3.13.18 .cache/pio-venv
uv pip install --python .cache/pio-venv/bin/python --require-hashes -r firmware/cardputer/requirements-pio.txt
```

Build both environments:

```sh
cd firmware/cardputer
PLATFORMIO_CORE_DIR="$PWD/../../.cache/platformio" PLATFORMIO_SETTING_ENABLE_TELEMETRY=no ../../.cache/pio-venv/bin/pio run -e cardputer -e cardputer-diag
```

This is the canonical invocation. It works from any directory if you give the project with `-d`, as in the worktree form below.

### Worktrees: share the core, never the libraries

**Share the core directory.** It holds about 5.4 GB of pinned packages that no build modifies, so one copy can serve every checkout and worktree on the machine.

**Keep everything else per checkout.** The libraries and the build stay under each checkout's `firmware/cardputer/.pio`, which is PlatformIO's default.

Don't set these, on the command line or in `platformio.ini`:
- `PLATFORMIO_LIBDEPS_DIR`, `PLATFORMIO_BUILD_DIR` or `PLATFORMIO_WORKSPACE_DIR`;
- the options `libdeps_dir`, `build_dir` or `workspace_dir`.

**Why it matters:** the engine is linked as `symlink://../../engine`. PlatformIO records the directory it was installed from (`.pio/libdeps/<env>/tandem-engine.pio-link`), so shared libraries compile another checkout's engine. That happened once (closeout review N3).

**The guard:** [`scripts/engine_guard.py`](scripts/engine_guard.py) runs first in every build and refuses, before compiling:
- any of those directories outside the project;
- an engine link that doesn't resolve to this checkout's `engine/`;
- a PlatformIO Core other than the pinned 6.2.0.

Before linking, it checks that the one `tandem-engine` library actually compiled came from this checkout's `engine/`. It prints `engine_guard: tandem-engine compiled from <path>`. If it refuses a link, delete the file it names; the next build links the right engine.

**It can't stop everything.** PlatformIO installs libraries and creates the build folder before any `pre:` script runs. So with a shared `PLATFORMIO_LIBDEPS_DIR`, `pio run` can still write a link into the other checkout's folder before the guard refuses. Then both checkouts refuse to build until you delete it, which fails safe. CI checks that the pre-link check actually ran in every environment it builds (all four).

**Building another checkout or a worktree:** one installation, wherever its one-time setup ran, serves every checkout. `TOOLS` is the `.cache` folder that holds it (`platformio/` and `pio-venv/`): the main checkout's after the setup above, or whichever checkout's `.cache` the setup actually ran in. Don't download a second copy, and don't move a working one; check what exists first (`"$TOOLS/pio-venv/bin/pio" --version` prints 6.2.0). Set `TOOLS`, and `WT` to the checkout to build, as absolute paths:

```sh
TOOLS=/ABSOLUTE/PATH/TO/TOOLS
WT=/ABSOLUTE/PATH/TO/WORKTREE
PLATFORMIO_CORE_DIR="$TOOLS/platformio" PLATFORMIO_SETTING_ENABLE_TELEMETRY=no "$TOOLS/pio-venv/bin/pio" run -d "$WT/firmware/cardputer" -e cardputer -e cardputer-diag
```

A checkout's first build downloads its own libraries (about 600 MB) into its own `.pio`. The guard's `engine_guard: tandem-engine compiled from <path>` line must name `$WT/engine` for each environment. Shown on 2026-12-12: the merge commit `e3cae1a`, clean, in a new worktree with no `.cache` of its own, built this way against the one existing installation; both guard lines named that worktree's engine (sizes in [embedded-platform.md](../../docs/research/embedded-platform.md#sizes)). The hardware session uses the same `TOOLS` ([runbook](../../docs/hardware-session-1.md#session-setup-every-terminal-window)), and its gate scripts find esptool through `PLATFORMIO_CORE_DIR`.

**Reproducibility:** two clean builds of one commit in two worktrees on one Mac gave byte-identical images (2026-12-11, `8627842`; again on 2026-12-12 for `e3cae1a`, in a worktree and a clone, `firmware.bin` and `firmware.elf` of both environments). That shows the build doesn't depend on the checkout's path. It is one machine and one toolchain install, so it doesn't establish cross-machine reproducibility. A Mac build and CI's Linux build of the same commit differ ([embedded-platform.md, Sizes](../../docs/research/embedded-platform.md#sizes) lists both for `e3cae1a`).

An incremental build over objects from another commit can differ. The commit time is passed to the compiler for `__DATE__`, and objects that weren't rebuilt keep the old one. Take digests from clean builds only (`rm -rf .pio/build/<env>` first), as CI does.

| Environment | Purpose |
|---|---|
| `cardputer` (default) | the firmware |
| `cardputer-diag` | hardware validation, after a key press: SD self-test, a measured library scan and content load (time, heap, stack), frame-push timing, a screen showing every key event and the keyboard reader's recoveries; typing `reset` and Enter restarts in software (no game) |
| `cardputer-d2` | **candidate, opt-in:** the game, reading each role from its compiled package (`<stem>.tpk`) instead of parsing its TOML (`-D TANDEM_COMPILED_ROLES=1`, `Game::Options::compiledRoles`). Version `X.Y.Z-d2+g<commit>`. The same saves as `cardputer`. Not hardware-validated [HW] |
| `cardputer-d2-diag` | the diagnostics build of `cardputer-d2`: measures the library scan and a role's load from its package |
| `cardputer-test` | **test build, opt-in, never for players:** the game plus a serial test protocol (`@tandem <verb>` lines: key and text injection at the keyboard controller or the engine, the screen as text, frame hash and dump, sync, state, memory, cues, software reset). Version `X.Y.Z-test+g<commit>`. Not hardware-validated [HW]; a result from it is not release evidence. Protocol, boundaries, release-separation proof and costs: [docs/research/test-build.md](../../docs/research/test-build.md) |

`cardputer` and `cardputer-diag` read TOML, as before; they contain the package reader too, unused (the engine compiles every source file), and the d2 environments differ from them only by the one define and the `-d2` version suffix. Building all four: `pio run -e cardputer -e cardputer-diag -e cardputer-d2 -e cardputer-d2-diag`.

Outputs, in `firmware/cardputer/.pio/build/<environment>/` (git-ignored; never commit them):

- `firmware.bin`: the **app-only image**. This is what Launcher installs.
- `firmware.elf`, `firmware.map`: for debugging and the audit.
- `bootloader.bin`, `partitions.bin`: only for a standalone install (below).
- `image-check.json`: the post-build check and audit report.

## What every build checks

`scripts/post_build.py` runs after `firmware.bin` is written. The build fails, and the image is renamed `firmware.bin.rejected`, unless:

- the image is app-only (magic 0xE9, first segment in DROM), for the ESP32-S3, with an 8 MB flash header, a correct checksum and appended SHA-256, nothing after it (unsigned), and no AA 50 at 0x8000 (Launcher would take it for a merged image);
- rounded up to 64 KiB it fits `custom_app_slot_budget` (0x200000, the largest Launcher app slot);
- the link map shows no remaining callers of the ESP-IDF flash write/erase functions or of `f_mkfs` (all go to `src/flash_guard.cpp`), no reference to the flash chip driver outside the flash libraries, and the rollback hook from `flash_guard`;
- the final ELF contains none of: the real flash write/erase functions, ROM flash writers, the flash status-register setters, NVS init (any variant) or erase, `f_mkfs`, OTA writes, core-dump erase, Wi-Fi or Bluetooth start-up, SPIFFS, LittleFS or wear-levelled FAT, `Update`, `Preferences`, `EEPROM`, Matter;
- the test build's hooks match the environment, by the ELF's symbols, the link map and the image bytes, each on its own: a release image holds no `testhooks` symbol or hook wrap of any kind, no object from `src/test_hooks/`, neither protocol string and no `-test` version; `cardputer-test` (`custom_test_hooks = yes`, files named `tandem-test.*`) holds all four wraps, both strings and the `-test` version; no image links the engine's own test seam (`...ForTests`, `TANDEM_TEST_HOOKS`). The symbol audit needs the sentinels `app_main` and `__wrap_esp_flash_write`, so a stripped ELF fails. `image-check.json` starts with `"version": 1, "test_build": …`; a check that can't run (an exception, nm failing) rejects the image, and the old JSON is deleted first.

What the checks can't cover: before `setup()` runs, ESP-IDF's flash driver sets the flash's Quad Enable bit if it is clear. That is a status-register write, not a partition write. Under Launcher, Launcher's QIO bootloader has already set the bit, so nothing is written. See [docs/deployment.md](../../docs/deployment.md). Standalone, the merged image's own bootloader (`bootloader_qio_80m.elf` from the framework libraries, in a DIO image header) sets it once if it is clear.

The same checks by hand, for any image. The map and the nm output are required: without either the check fails rather than skip its audits. For the test build add `--test-build --firmware-version 0.1.0-test` and use its file names (`.pio/build/cardputer-test/tandem-test.*`). `--env` records the env in the report, as a build does; the release-write guard refuses a report without one.

```sh
cd firmware/cardputer
"$PWD/../../.cache/platformio/packages/toolchain-xtensa-esp-elf/bin/xtensa-esp32s3-elf-nm" .pio/build/cardputer/firmware.elf > .pio/build/cardputer/nm.txt
python3 -I scripts/image_check.py .pio/build/cardputer/firmware.bin --map .pio/build/cardputer/firmware.map --nm-output .pio/build/cardputer/nm.txt --env cardputer --json
```

## Reproducible builds

A given commit builds to the same bytes, from any checkout path (verified on one Mac; see the research doc for the recorded digests and limits). The version string `X.Y.Z+g<commit>` is part of the image, so every commit has its own digest, and a tree with any change (an untracked file too), or whose status Git can't read, gets `.dirty` appended.

To check, build twice from clean and compare:

```sh
cd firmware/cardputer
rm -rf .pio/build
PLATFORMIO_CORE_DIR="$PWD/../../.cache/platformio" PLATFORMIO_SETTING_ENABLE_TELEMETRY=no ../../.cache/pio-venv/bin/pio run -e cardputer
shasum -a 256 .pio/build/cardputer/firmware.bin
```

## Tests

Host tests of the pure C++ parts (no device, no PlatformIO). The suite includes the test build's protocol, with a session driven through the real engine and `SdStorage` (`tandem_firmware_test_hooks_tests`):

```sh
cmake -S firmware/cardputer/host-tests -B build-fw-tests
cmake --build build-fw-tests -j
ctest --test-dir build-fw-tests --output-on-failure
```

Tests of the engine guard, the image check, the wrong-device gate (against a fake esptool), the factory backup check (a fake esptool and a synthetic 8 MiB flash), the SD card check (against a fake `diskutil`; the tests never reach the real one), the card manifest (scratch folders), the status-line summary, the extra scripts (the post-build check and the version label, run with a fake SCons env), the release-write guard (synthetic images) and the stack bound:

```sh
python3 -I firmware/cardputer/scripts/test_image_check.py
python3 -I firmware/cardputer/scripts/test_engine_guard.py
python3 -I firmware/cardputer/scripts/test_device_gate.py
python3 -I firmware/cardputer/scripts/test_factory_backup.py
python3 -I firmware/cardputer/scripts/test_card_check.py
python3 -I firmware/cardputer/scripts/test_card_manifest.py
python3 -I firmware/cardputer/scripts/test_status_summary.py
python3 -I firmware/cardputer/scripts/test_extra_scripts.py
python3 -I firmware/cardputer/scripts/test_write_guard.py
python3 -I firmware/cardputer/scripts/test_stack_bound.py
```

## SD card

FAT32 (FAT12/16 also work; exFAT does not). Copy each adventure's directory to `/tandem/adventures/<directory>/`.

- **For `cardputer-d2`:** copy what `tandem-headless compile --content content --adventure <dir> --out <staged>` staged in `<staged>/<dir>` instead (`adventure.toml` and one `.tpk` per role), and compile again after every content edit. Each build reads only its own files, and both write the same saves, but only while the packages are compiled from the TOML beside them: the device doesn't notice a package compiled before an edit, and progress the older content doesn't know is dropped from the next save (ADR-0004's rule for content that changed). Stage only the compile's output, and check a staged folder with `walkthrough --compiled --packages` before copying it. See [content-format.md, Compiled role packages](../../docs/content-format.md#compiled-role-packages).

- **The library:** the game opens on the engine's library screen (`Game::Options::library`). It lists every directory in `/tandem/adventures` by title, in directory-name order: up to 16, hidden names (`.…`) skipped. A directory whose `adventure.toml` doesn't load is listed as unplayable. Two directories with the same `id` are both refused, because they would share saves. A card with one adventure shows a one-entry library.
- **Saves:** each adventure keeps its saves under its own `id`, in `/tandem/saves/<id>/slot0/<role>.sav` and `slot1/`; the firmware creates those folders. Choosing another adventure and coming back resumes where each one was.
- **Diagnostics:** the build measures the library scan, then the load of the first adventure listed, or of the one named by `-D TANDEM_ADVENTURE_DIR=\"name\"` if its build flags add it. It writes only under `/tandem/saves/_diag/`, and only after a key press.
- **Safety:** the card is never formatted. Nothing outside `/tandem` is read or written.

Errors and retries:

- **Before the game starts** (a card that won't mount), the firmware shows its own "No SD card" screen; Enter tries again, as on the engine's error screen, and each attempt remounts the card.
- **Once the game runs,** the engine's error screen handles everything else: an empty or missing `/tandem/adventures`, content that doesn't load, a card it can't reach. **Enter tries again**: the engine calls `Storage::refresh()` on the content and then the saves storage. Both hold the one `SdCard`, so each remounts the card (`SD.end()`, then `SD.begin()` without formatting; two remounts per Enter). Then the engine reads again. A refresh never creates, changes or deletes a file.
- **After a failed save** (a card pulled mid-game), the engine refreshes the saves storage once before the next save, so a card put back takes saves again.
- **While the card isn't mounted** (after a remount failed), every read is Failed and every write refused, before any file call. With nothing mounted at `/sd`, ESP-IDF's VFS answers every `open` with ENOENT (`vfs.c`, `esp_vfs_open`) [V ESP-IDF v5.5.5], which would read as Missing; a save that can't be reached must never look like no save. Otherwise only ENOENT is Missing. Which errno a *stale* mount (a card pulled without a remount) gives is [HW].

## Status lines

Both environments report memory, stack and frame timing on the USB serial console (the ESP32-S3's USB-Serial/JTAG port, `/dev/cu.usbmodem*` on macOS; the baud rate is ignored on this port). Each report is one line of `key=value` pairs:

```text
[tandem] status v=1 ev=play up_ms=61000 heap_total=... heap_free=... ... formats_refused=0 fw=0.1.0+g1234567
```

When a line is written (`ev`):

| `ev` | When |
|---|---|
| `boot` | once, right after the 64,800-byte frame buffer is allocated (also before the "Out of memory" screen) |
| `start` | the game was created: `adventure.toml` loaded, and a role if one was resumed |
| `slow` | after a key the game took 20 ms or more to handle: a role load, a save |
| `play` | every 10 s while playing; frame and key figures cover those 10 s, then start again |
| `ask` | any input from the host (press Enter in the monitor): first the kept `boot` and `start` lines again, unchanged, then `ask` with the figures now. A console opened late still gets the startup figures. The diagnostics build does the same once after its report |

Keys, always all of them and in this order. Every value is a decimal integer except `ev` and `fw`:

| Key | Meaning |
|---|---|
| `v` | format version, 1. New keys are only ever appended; `v` changes when a meaning changes |
| `up_ms` | `millis()` when the line was sampled |
| `heap_total` | size of all internal, byte-addressable heap regions (`heap_caps_get_total_size(MALLOC_CAP_INTERNAL \| MALLOC_CAP_8BIT)`): the application's heap, not the chip's 512 KiB of SRAM |
| `heap_free` | free bytes in those regions now |
| `heap_largest` | the largest block one allocation could get now (fragmentation shows as `heap_largest` far below `heap_free`) |
| `heap_min` | the lowest `heap_free` since boot (ESP-IDF's low-water mark) |
| `stack_size` | the loop task's stack, 16,384 B |
| `stack_free_min` | the loop task's high-water mark: bytes of its stack never touched since it started |
| `frames` | frames rendered and pushed in the window |
| `push_avg_us`, `push_max_us` | time to push one frame to the panel (`presentFrame`: 64,800 bytes over SPI) |
| `render_avg_us`, `render_max_us` | time for `Game::render` to draw one frame into the buffer |
| `key_max_us` | the slowest key the game handled in the window |
| `key_us` | the key that caused an `ev=slow` line; 0 otherwise |
| `dropped` | lines not written since boot because the port had no room |
| `flash_refused`, `formats_refused` | flash writes and SD formats refused by `flash_guard` since boot; anything but 0 is a finding |
| `fw` | the firmware version (`X.Y.Z+g<commit>`, `.dirty` for a changed tree) |
| `boot` | eight hex digits drawn at boot (`esp_random`), the same on every line of one run: a new value is a new boot, and an `ask`'s replay keeps the old one |
| `reset` | why the chip last reset (`esp_reset_reason`): `poweron`, `usb`, `sw`, `ext`, `deepsleep`, `jtag`, `sdio`, or a problem: `panic`, `int_wdt`, `task_wdt`, `wdt`, `brownout`, `cpu_lockup`, `pwr_glitch`, `efuse`, `unknown` |
| `disp_w`, `disp_h` | the display's width and height once its rotation is set (M5GFX `width()`, `height()`): 240 and 135. Anything else means the engine's frame is shown turned or clipped |

What the figures mean and how to read them on a device: [docs/hardware-session-1.md](../../docs/hardware-session-1.md#reading-the-status-lines). `scripts/status_summary.py LOG...` summarises a session's logs as JSON (boot and start figures, extremes during play, restarts) and exits 1 if it finds a problem: a restart (a boot line an `ask` didn't replay, or a `[tandem] last reset: …` line), refused writes, less than 1 KB of stack left, a `.dirty` or mixed build, a display that isn't 240 × 135 (`disp_w`, `disp_h`; older lines without them aren't judged), or a status line it can't parse. Its `evidence` lists what the logs hold; partial logs are not a problem. Lines with a boot id that repeat exactly (an ask's replay, a log read twice) count once. `--session 1` also gives a verdict on whether the logs are session 1's complete evidence: `complete` (exit 0), `problems` or `incomplete` (exit 1, with `session.missing` naming what isn't there: four boots with a reset reason, a boot line, a start, a slow line, 12 play lines from one boot with frames in that boot, no dropped lines). `session.boots` lists every boot with its reason from any line; in session 1 any reason but `poweron` or `usb` is a problem.

The lines never slow the game: one is written only if the USB transmit buffer (2 KB) can take all of it at once, otherwise it is dropped and counted. Every other serial write is non-blocking too (`Serial.setTxTimeoutMs(0)`): what doesn't fit is dropped, including ESP-IDF's own log lines, which share the port and can split a status line (the summary counts unparsable lines). Arduino's `HWCDC::write()` would otherwise wait up to about 2 s per call once the buffer is full while USB is connected and nothing reads (Arduino-ESP32 3.3.12 `cores/esp32/HWCDC.cpp`: 20 retries of `tx_timeout_ms` = 100 ms) [V source]. Nothing allocates: a frame costs two pairs of `micros()` calls, and a line is formatted into a static buffer. The `ev=start` line replaces the earlier `game started:` report, and `ev=boot` the `boot:` report.

## Standalone install (owner only, never for Launcher)

Under Launcher, only `firmware.bin` is used. For a standalone test on a **disposable** device, a merged image holds the bootloader, partition table (`default_8MB.csv`), `boot_app0.bin` and the app. This command only creates a file. Writing it to a device needs the owner's approval and the validation plan's preconditions; the first session's exact procedure, behind a wrong-device gate, is [docs/hardware-session-1.md](../../docs/hardware-session-1.md). `keep` leaves every image header as built (DIO, 80 MHz, 8 MB; the bootloader is the framework's `bootloader_qio_80m.elf`), the same bytes PlatformIO's own upload writes:

```sh
cd firmware/cardputer
../../.cache/platformio/packages/tool-esptool/esptool --chip esp32s3 merge-bin --output .pio/build/cardputer/merged-standalone-NOT-FOR-LAUNCHER.bin --flash-mode keep --flash-freq keep --flash-size keep 0x0 .pio/build/cardputer/bootloader.bin 0x8000 .pio/build/cardputer/partitions.bin 0xe000 ../../.cache/platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin 0x10000 .pio/build/cardputer/firmware.bin
```

## Notes for changing the build

- Pins live in `platformio.ini`. Change one on purpose, rebuild, and update the research doc's stack table and sizes in the same change.
- Everything compiles as the framework's C++20 (`gnu++2a`). Forcing `-std=gnu++17` links Matter, Bluetooth and Wi-Fi (+581 KB); see the research doc.
- `-D BOARD_ID=24` fixes the board. Without it M5GFX probes pins the LoRa Cap uses and writes NVS.
- `src/main.cpp` sets the display's rotation to 0. M5GFX 0.3.1 offsets this panel's rotation by 1, so 1 (the value in M5Cardputer's examples) gives a portrait that turns and clips the frame ([research doc](../../docs/research/embedded-platform.md#display)). After any change to the display set-up or the M5GFX pin, check `disp_w=240 disp_h=135` in the status lines.
- The `-Wl,--wrap` flags and `src/flash_guard.cpp` belong together. The post-build audit fails if one is missing.
- `src/main.cpp` sets the loop task's stack to 16 KB (content loading needs more than Arduino's 8 KB), mounts the SD card with two file slots (each costs 4 KB of heap), sets the USB serial transmit buffer to 2 KB (status lines), and pushes at most about 30 frames per second. After a crash, watchdog or brownout reset it waits for a key before loading content.
- M5Cardputer is started without its keyboard reader (`begin(cfg, false)`); `src/keyboard.cpp` reads the TCA8418 itself (docs/keyboard.md, "Our own reader"). Don't turn the library's reader back on.
- toml++ is configured only by the engine (`engine/src/toml_config.hpp`); the firmware adds just its include path. Don't define `TOML_*` macros here.
- `scripts/stack_bound.py` computes the static worst-case stack of a built image (measurement only): `python3 -I firmware/cardputer/scripts/stack_bound.py firmware/cardputer/.pio/build/cardputer/firmware.elf --toolchain .cache/platformio/packages/toolchain-xtensa-esp-elf/bin`, from the repository root. A root that objdump shows only as data words is an error, not a bound of 0; reached functions counted as 0 are listed as `UNDECODED` (tests: `scripts/test_stack_bound.py`).

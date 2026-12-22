# Test build: a serial test protocol for the Cardputer firmware

An opt-in firmware build, `cardputer-test`, that lets a host program drive and observe the game over the USB console: inject keys, read the screen as text, hash or dump the frame, wait for the display to settle, read the game's state, memory and cues, and restart the device. The release builds don't contain it, and the build proves that. Written 2026-12-20, from source, host tests and builds only.

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved. Evidence levels: SRC (source reading), HOST (host tests), NATIVE, EMU, HW-INST (this build on a device), HW-REL (a release build on a device), HUMAN.

## Status

| State | What |
|---|---|
| Implemented | `src/test_hooks/` (protocol and device glue), `[env:cardputer-test]`, the release gate in `post_build.py` / `image_check.py`. A candidate [release-write guard](#release-write-guard-candidate) (`scripts/write_guard.py`) that no procedure runs yet |
| Automatically validated | HOST: 46 doctest cases (`tandem_firmware_test_hooks_tests`), including a session driven end to end through the real engine and the firmware's `SdStorage`: play, a save, a fresh game over the same saves resuming to the same state and screen, a frame dump decoded back to the frame buffer, and keyboard-controller and engine-level input reaching the same state, screen and frame hash; 19 targeted protocol mutants, all killed. The gate: 39 unit tests, 26 targeted mutants (all killed), 9 deliberate-fault builds and a stripped-ELF bypass, all rejected. Release images byte-identical to `main` at `d60b536` (clean builds). All on 2026-12-20. The release-write guard (2026-12-21): its tests on synthetic artifacts, targeted mutants (every one killed or equivalent), cases on real builds of all five envs and of `main`, and the release images byte-identical with and without it ([Verification](#release-write-guard-candidate)) |
| Interactively tested | **Nothing** |
| Hardware-validated | **Nothing.** The test build has never run on a device. When it does, the evidence is HW-INST: about the test build, not the release firmware (see [Limitations](#limitations)) |

## Build and use

```sh
cd firmware/cardputer
PLATFORMIO_CORE_DIR="$PWD/../../.cache/platformio" PLATFORMIO_SETTING_ENABLE_TELEMETRY=no ../../.cache/pio-venv/bin/pio run -e cardputer-test
```

The version reads `X.Y.Z-test+g<commit>`, and the files are `.pio/build/cardputer-test/tandem-test.{bin,elf,map}`: never `firmware.bin`, so no step that copies or merges `firmware.bin` picks up a test image (`scripts/progname_test_build.py`; the post-build check fails a test image under the release name). `pio run -e cardputer-test -t upload` refuses and writes nothing: the env's upload is `scripts/refuse_upload.py` (`upload_protocol = custom`, so PlatformIO doesn't search for a port either [V platform-espressif32 8.0.0 `builder/main.py`]; checked with `-t envdump`, the upload itself was not run). A test build whose env uploads any other way fails its own build (`post_build.py`, `image_check.audit_upload`); `test_extra_scripts.py` checks the same of `platformio.ini`, runs the refusal, and runs `post_build.py` on synthetic builds. The check runs when the image is built. Under PlatformIO's default auto-clean, a changed configuration rebuilds the image, so the check catches an edited or copied test env at its next build; with `--disable-auto-clean` it may not run at all ([Limitations](#limitations)). `pio debug` writes through the debug server instead (OpenOCD's `program_esp`, which ignores `upload_protocol`), so the env sets `debug_load_cmds` to a gdb `echo`: a debug session loads nothing [V offline: the debug configuration `pio debug` builds, rendered with `debug_tool = esp-builtin` and `cmsis-dap`, has no `program_esp` for this env and four for `cardputer`; no session was started]. `image-check.json` starts with `"test_build": true`, and the build prints `Image check: test_build: true (TEST BUILD: ...)`.

Host tests (no device, no PlatformIO), from the repository root:

```sh
cmake -S firmware/cardputer/host-tests -B build-fw-tests
cmake --build build-fw-tests -j
ctest --test-dir build-fw-tests --output-on-failure
```

`tandem_firmware_test_hooks_tests` is this build's suite; `tandem_firmware_host_tests` is the rest of the firmware's.

## Boundaries chosen, and why

**Input, two seams, both kept.**

| | Keyboard controller (`raw`, `key`, `text`) | Engine (`ekey`, `etext`) |
|---|---|---|
| Where | `KEY_EVENT` bytes appended to what `drainKeyEvents` read from the TCA8418 in that poll (link wrap) | a `KeyEvent` passed to `main.cpp`'s own `handle()` before the loop body runs |
| What runs | `decodeKeyEvent`, M5Cardputer's key table, the held-key tracker (Shift, Fn, Ctrl, Opt, auto-repeat), `KeyTranslator`, `handle()`, the engine | `handle()` and the engine |
| What doesn't | the I2C transfers and the controller's own count and interrupt registers; the physical matrix | all of the keyboard path |
| Cost | 2 to 4 controller events per key, one per poll (5 ms + one loop pass each) | one event per loop pass |

The controller seam is the narrowest one that still runs every line of adapter keyboard logic: the wrap keeps the real I2C read and adds at most one injected event after the controller's own, while the 10-slot FIFO has room. A fake `Tca8418Bus` would be one level lower, but `Keyboard` owns its bus, so swapping it needs a change to release code. For `key` and `text` the device works out which key to press from its own table: for each character it tries every key alone, with Shift and with Fn, through a fresh `KeyTranslator`, and the first that types the character wins (`(` is Shift+9, Up is Fn+`;`). So the route comes from the translator under test, never from a second copy of the keymap, and every printable ASCII character and named key has a route [V HOST: all 95 printable characters and 8 named keys, decoded back through the real pipeline]. Engine-level injection stays for content tests that shouldn't depend on the keyboard. Both reach the same state and frame [V HOST].

**Observation.**
- `screen`: the engine's logical screen (`Game::screenText()`: title, 11 body rows, footer) while playing; otherwise the adapter's own text screen (error, waiting, SD notices), recorded from `showMessage` (link wrap). The text the engine drew, not pixels read back from the panel.
- `frame` / `dump`: the RGB565 framebuffer that `presentFrame` pushes, hashed with FNV-1a 64 or sent run-length encoded, with the buffer's own size and the panel's size as M5GFX reports it (`disp_w`, `disp_h`, as in the status lines), so a rotation regression shows through the protocol. Not the panel's own memory, which nothing reads back [I].
- `sync`: waits until the engine has nothing new to draw and no frame has been presented for a quiet period. Needed because the typewriter reveal draws text over many frames; a bare "nothing pending" check returned mid-reveal in testing [V HOST].
- `state`: `Game::snapshot()` (screen, role, scene, flags, items, error).
- `mem`: the status reporter's own readings (heap, minimum free stack, guard counters).
- `cues`: drains the engine's cue queue, which the release firmware never reads.

**Control.**
- `reset`: `esp_restart()` 300 ms after the reply is written, as the diagnostics build's typed reset does. The next boot reports `reset=sw`.
- **Unexpected resets:** already detectable without the test build [V SRC `status_report.cpp`, `main.cpp`]: every status line carries `boot=` (a random id drawn at boot) and `reset=` (`esp_reset_reason()`), and a crash reset prints `[tandem] last reset: <why>`. `hello` reports the same two values, so a host compares the boot id across commands: a new id it didn't ask for is an unexpected reset.
- **Save and resume:** no dedicated hook. Record `state` and `screen`, `reset`, wait for the new boot id, navigate back (`text 12`: the first adventure, the second role), and compare. The host test does exactly this against a fresh game over the same save directory [V HOST]; on a device it also needs the card [HW].

## Protocol (version 2)

This section is the specification; fake devices that test a protocol client follow it. Where the two disagree, the code (`src/test_hooks/test_protocol.cpp`) and its tests are right and this text is the bug.

Version 2 (after review of version 1): `frame` reports the buffer's real `w`/`h` and `disp_w`/`disp_h`; `dump` and `sync` add `panel=`; `mem` adds `heap_start`; a stale unfinished line is dropped (`err - stale`); an error's verb and detail end in `\~` when cut; protocol lines leave 512 B free in the port's buffer for status lines.

### Transport and coexistence

USB Serial/JTAG (the console the status lines use), 8-bit bytes, no flow control. **Every host byte that is not part of a command line still asks for a status report**, exactly as in the release firmware, so `status_summary.py` and the hardware sessions' capture tools keep working unchanged (their periodic `\n` still asks).

### Host to device

- A **command line** starts with `@` at the start of the stream or right after CR or LF, and ends at CR or LF (CR LF counts as one end). Its bytes are not status requests. Every other byte, including line ends, is.
- Grammar: `@tandem[ <id>] <verb>[ <args>]`, single spaces. `<id>` is 1 to 8 decimal digits, echoed in the reply; without one the reply shows `-`. `<args>` is everything after the verb and one space.
- At most 160 bytes per line, line end excluded. A longer line is dropped whole. At most 2 complete lines wait; a further one is dropped. Send one command, wait for its terminal line, then send the next.
- **A stale line:** a command line still unfinished when an `@` arrives 500 ms or more after its last byte is dropped, and that `@` starts a new command line (reported as `err - stale`). Not a plain timeout: someone typing a command in a terminal can pause.
- **Resync** (at the start of every host session, and after any timeout or unexpected reply): send `\r\n` (it ends any unfinished line; that line's reply, if any, is discarded), then `@tandem <random id> hello`, and discard every line until `[tandem] test <that id> ok hello`. A line end before every command is **not** recommended: each byte outside a command asks for a status report, and an ask writes up to three status lines (Boot, Start, Ask), about 1.3 KB per command.

### Device to host

Every protocol line starts `[tandem] test `, is at most 256 bytes with its `\n`, and is written whole or not yet: never split, never dropped. The device writes a line only when the USB buffer would still have 512 B free afterwards, so a dump never crowds out status lines; the game keeps running meanwhile. Status lines and other `[tandem]` lines can appear between protocol lines.

- Data line: `[tandem] test <id> <kind> <payload>`. The payload may be empty: the line then ends in the space after `<kind>` (`line 7 `, `adventure `).
- Terminal line, exactly one per command: `[tandem] test <id> ok <verb> <key=value ...>` or `[tandem] test <id> err <verb|-> <code>[ detail=<value>]`. The verb is escaped and cut to 16 characters, the detail to 64, each ending in `\~` when cut.
- Framing errors, outside any command: `[tandem] test - err - line-too-long detail=<n>`, `[tandem] test - err - busy detail=<n>` and `[tandem] test - err - stale detail=<n>` (`n` lines dropped).
- `[tandem] test <id> err - internal` would mean a device bug (a line that didn't fit); every field has a bounded width, and the tests drive each to its maximum without it.

**Escaping**, in payloads and values: `\` → `\\`, `[` → `\x5b` (so no payload can look like a status line to the summary tools), bytes outside 0x20–0x7E → `\xHH`. In `key=value` fields also space → `\x20` and `=` → `\x3d`. An empty value is `-`. A value cut to fit ends in `\~`.

### Verbs

| Command | Reply (terminal line after `ok`) | Errors |
|---|---|---|
| `hello` | `hello proto=2 fw=<version, escaped, at most 48> boot=<8 hex> reset=<reason> mode=<error\|waiting\|playing\|other> up_ms=<n>` | |
| `help` | `help verbs=hello,key,text,raw,ekey,etext,screen,frame,dump,sync,state,mem,cues,reset,help` | |
| `key <name> ...` | `key items=<n> steps=<n> ms=<n>` once every event went in | `unknown-key detail=<word>`, `no-route`, `bad-args`, `too-many` |
| `text <chars>` | `text items=<n> steps=<n> ms=<n>`; the characters are everything after `text ` (spaces included) | `bad-char`, `no-route`, `bad-args`, `too-many` |
| `raw <hex> ...` | `raw items=<n> steps=<n> ms=<n>`: controller `KEY_EVENT` bytes as given (bit 7 = press, low 7 bits = key number) | `bad-hex detail=<token>`, `bad-args`, `too-many` |
| `ekey <name> ...`, `etext <chars>` | as `key` / `text`, through the engine seam | as `key` / `text` |
| `screen` | data `line <row> <text>` for **every** row, empty ones included (13 while playing: title, 11 body rows, footer), then `screen source=<game\|adapter\|none> rows=<n> hash=<16 hex>[ truncated=1]` (hash: FNV-1a 64 of the raw text, rows joined by `\n`; `truncated=1` when the text passed the 768-byte capture or its lines the 2,048-byte buffer) | |
| `state` | data `adventure <dir>` **always first** (empty payload when there is none), then `error <text>` if any, a `flag <name>` per flag and an `item <name>` per item, then `state screen=<s> role=<r> scene=<s> flags=<n> items=<n>[ truncated=1]` (screen at most 23 characters, role and scene at most 65, cut with `\~`; counts are the snapshot's, `truncated=1` when rows were left out) | `no-game detail=<mode>` |
| `frame` | `frame hash=<16 hex> w=<buffer width> h=<buffer height> pending=<0\|1> presents=<n> panel=<engine\|adapter> disp_w=<panel width> disp_h=<panel height>` | `no-frame` |
| `dump` | data `dump <seq> <base64>` (seq from 0; each chunk 144 bytes of encoded data, 192 characters, the last shorter), then `dump fmt=rgb565le enc=rle16 w=<n> h=<n> bytes=<n> chunks=<n> hash=<16 hex> panel=<engine\|adapter>`; `bytes` is the rle16 data's length before base64; `hash` is the frame's at the start | `changed` (a frame was presented, or the pixels changed, while it went out: dump again), `no-frame` |
| `sync [<timeout_ms> [<quiet_ms>]]` | `sync ms=<waited> frame=<16 hex> presents=<n> panel=<engine\|adapter>` once nothing is pending and no frame was presented for `quiet_ms` (default 3000 / 250; timeout at most 60000). `quiet_ms` must exceed the typewriter's step, 1000 / `text_speed` ms (17 ms at the example's 60 characters/s; the 33 ms frame interval also applies), or `sync` can return mid-reveal | `timeout detail=<n>ms`, `bad-args detail=<args>` |
| `mem` | `mem up_ms= heap_total= heap_free= heap_largest= heap_min= stack_size= stack_free_min= flash_refused= formats_refused=` (decimal) `heap_start=<8 hex>` (where the heap begins: see [Measurements](#measurements)) | |
| `cues` | `cues n=<n> list=<name,name,...\|->` (drains up to 16) | |
| `reset` | `reset delay_ms=300`; the device restarts 300 ms after writing it, and reads no further command | |
| anything else | | `unknown-verb`; malformed lines: `not-tandem`, `bad-id`, `no-verb` (verb `-`) |

Key names: `enter`, `esc`/`escape`, `up`, `down`, `left`, `right`, `tab`, `bksp`/`backspace`, `space` (the headless runner's key-script names). Injection commands are checked whole before the first event goes in, so a bad item changes nothing. At most 48 items per command. `steps` counts controller events (`raw`, `key`, `text`) or engine events.

**Frame hash:** FNV-1a 64 (offset basis 0xcbf29ce484222325, prime 0x100000001b3) over every pixel's two bytes, low byte first, row-major. The simulator and the headless runner can compute it from their own framebuffer. **A host decoding a dump should hash the decoded pixels and compare with `hash=`**: the device's own check catches a frame presented during the dump, but the decoded hash is the end-to-end proof.

**`rle16`:** a sequence of runs, each a header byte `h` then pixels as little-endian 16-bit values. `h < 0x80`: `h + 1` literal pixels follow. `h ≥ 0x80`: one pixel follows, repeated `h − 0x7E` times (2 to 129). The base64 is standard, with padding, per chunk.

Example, as the host test's session wrote it (2026-12-20; the closing `frame` was added for this example):

```text
@tandem 24 text fern
[tandem] test 24 ok text items=4 steps=8 ms=160
@tandem 25 key enter
[tandem] test 25 ok key items=1 steps=2 ms=40
@tandem 26 sync 20000
[tandem] test 26 ok sync ms=840 frame=ef1ddf4ac48f8e8d presents=288 panel=engine
@tandem 28 key enter
[tandem] test 28 ok key items=1 steps=2 ms=40
@tandem 29 sync 20000
[tandem] test 29 ok sync ms=260 frame=9a85fe9a9e91d2c8 presents=289 panel=engine
@tandem 30 state
[tandem] test 30 adventure example
[tandem] test 30 flag greenhouse_open
[tandem] test 30 item watering_can
[tandem] test 30 ok state screen=scene role=gardener scene=potting_shed flags=1 items=1
@tandem 34 frame
[tandem] test 34 ok frame hash=9a85fe9a9e91d2c8 w=240 h=135 pending=0 presents=289 panel=engine disp_w=240 disp_h=135
```

(`ms` values from the host test, where a loop pass is 20 ms; on a device they are [HW].)

## Release separation

Mechanisms, each independent of the others:

1. **No release source changes.** `src/test_hooks/test_main.cpp` compiles `main.cpp` unchanged inside itself (`#include "../main.cpp"`), and the test env leaves `main.cpp` itself out. The image embeds the ELF's SHA-256, so even a shifted line number in a release file would change the release image's bytes; no release file was edited [V].
2. **Source filter.** `[env]` sets `build_src_filter = +<*> -<.git/> -<.svn/> -<test_hooks/>` (PlatformIO 6.2.0's default `+<*> -<.git/> -<.svn/>` [V `piobuild.py` `SRC_FILTER_DEFAULT`], minus the folder). Only `cardputer-test` overrides it.
3. **Compile guard.** Every file in `test_hooks/` stops at an `#error` before any of its code unless `TANDEM_FW_TEST_HOOKS` is defined: `test_main.cpp` and `test_protocol.hpp` directly, `test_protocol.cpp` through its first line, which includes that header. Only `cardputer-test` defines the macro, in `build_src_flags` (project sources only). The name differs from the engine's own `TANDEM_TEST_HOOKS` (its desktop tests' role-source seam): `build_flags` would reach the engine library and compile that seam into the firmware.
4. **The gate** (`image_check.py`, run by `post_build.py` on every env). It fails closed: an exception anywhere in the check, a missing map or ELF, or nm failing rejects the image (renamed `.rejected`), and the previous `image-check.json` is deleted before the check starts, so a stale pass can't survive. Three independent pieces of evidence:
   - **The ELF's symbols** (`nm`). nm output must define the sentinels `app_main` and `__wrap_esp_flash_write`, so a stripped ELF or empty output can't pass as "no hooks". A release ELF fails on any symbol of any type, defined or referenced, whose name contains `9testhooks` (the namespace, in vtables, guard variables, statics, clones such as `.constprop.0`) or starts with a hook wrap (`__wrap__Z4loopv`, `__wrap__ZN6tandem9cardputer`).
   - **The linker map** (`--cref`), read separately from nm: a release map fails on any object from `/test_hooks/` or any `9testhooks` name; a test map must contain `test_hooks/test_main.cpp.o`.
   - **The image bytes**, which need no ELF: a release image fails if it holds `[tandem] test `, `@tandem` or a `-test` version string; a test image fails without all three. The version string the build declares is checked too.

   A test build (`custom_test_hooks = yes`; any other value counts as release, so a typo fails closed) fails unless all four wraps are linked and both strings and the `-test` version are present: the two can't pass for each other. No build may link the engine's `...ForTests` seam. Run by hand, `image_check.py` requires `--map` and `--nm-output` and reports a failure for each one missing; the image checks run regardless ([README](../../firmware/cardputer/README.md#what-every-build-checks)). Its JSON starts with `"test_build": true|false`.

   **Recommendation (not applied; the runbook is the owner's):** every write chain, [hardware session 1](../hardware-session-1.md) stage 3's first, should run the [release-write guard](#release-write-guard-candidate) before the write, so a test image can't be written to a player's device by a mixed-up path. A check of `"test_build": false` alone would pass a stale or swapped report, a renamed test image and every build of `main`, whose gate doesn't write the key.

**Deliberate faults** (temporary envs, 2026-12-20; each built, then `platformio.ini` restored):

| Fault | Result |
|---|---|
| a release env compiling the hooks with the macro and wraps | rejected: map objects, map symbols, hook symbols, both strings |
| the hooks compiled without the macro | compile error: both `#error` lines |
| `cardputer-test` with `custom_test_hooks = no` | rejected: map objects and symbols, hook symbols, both strings, the `-test` version in the image and as declared |
| `custom_test_hooks = yes` and a `-test` version on a plain release env | rejected: named `firmware.bin`, no `test_main.cpp.o` in the map, four seams missing, strings missing |
| `cardputer-test` without the loop wrap | rejected: `__wrap__Z4loopv` not linked |
| `cardputer-test` without the `drainKeyEvents` wrap | rejected: that wrap not linked. **It links:** `--gc-sections` drops the unreferenced wrapper and its `__real_` reference, so only the gate catches a seam that stops matching |
| `-D TANDEM_TEST_HOOKS=1` in a release env (the engine seam) | rejected: `compiledRolesForTests`, `roleSourceWrapperForTests`. **The first version of the gate passed this build:** it matched only the setters, which `--gc-sections` drops; now any `_ZN6tandem...ForTests` symbol |
| `cardputer` built with `PLATFORMIO_BUILD_SRC_FILTER="-<main.cpp> +<test_hooks/>"`, `PLATFORMIO_BUILD_SRC_FLAGS=-DTANDEM_FW_TEST_HOOKS=1`, `PLATFORMIO_BUILD_FLAGS=-Wl,--strip-all` (a reviewer's bypass) | rejected: map objects, map symbols, no sentinels in nm's output. **Version 1 of the gate passed it:** nm printed nothing, and without the wraps even the protocol strings were dropped |
| `custom_app_slot_budget = not-a-number`, then again over a planted passing `image-check.json` | rejected both times: "image check could not run: ValueError ...", image renamed, the JSON replaced by the failure |

**Mutation check** of the gate (scratch copies, `test_image_check.py` as the oracle): 26 mutants, all killed, among them the four that survived version 1's tests (the version tested by suffix, an anchored symbol pattern, global symbols only, an empty nm output skipped) and the map, image-only and command-line checks. Mutants survived where the tests iterated over the gate's own lists (a protocol string, a required seam, a sentinel dropped); those values are now pinned literally, and the four `-Wl,--wrap=` flags are read from `platformio.ini`. `post_build.py`'s reading of `custom_test_hooks`, its file-name check, its upload check and its exception handling are covered by the real builds above and by `test_extra_scripts.py`, which runs `post_build.py` as PlatformIO does, with a fake SCons env, on synthetic builds; a mutant of each fails it.

**Mutation check** of the protocol (`tandem_firmware_test_hooks_tests` as the oracle): 19 mutants, all killed, among them the eight a review found surviving (items limit, both `truncated=1` paths, `no-frame`, the byte after a CR-ended command, 0x1F escaping, chunk size, line limit; the limits are now pinned as the spec's literals) and the version 2 changes (stale rule, headroom, presents check, cut markers, real sizes, `panel=`, field widths).

**Byte identity [V].** Each release env built from clean (`rm -rf .pio/build/<env>`) from the test build's firmware tree as first written (2026-12-20), with the version and `SOURCE_DATE_EPOCH` taken from a clean worktree of `main` at `d60b536` (`GIT_DIR`/`GIT_WORK_TREE` pointing at it, `GIT_OPTIONAL_LOCKS=0`), against the same envs built in that worktree with its own libraries:

| Env | `firmware.bin` SHA-256 (both builds) |
|---|---|
| `cardputer` | `ff3eb55ad8818e864b998b24e646a9a23623513032d02c494d4788288209e0bb` (ELF `85fc08f9…` also equal) |
| `cardputer-diag` | `d915e806247e422311707af1e97146941be320eeee3bb4a7c541d43b872d62d3` |
| `cardputer-d2` | `906be3ed1d9fd049d4deab5ac909eff503250e0db1d15ed725db7cb065ef31ff` |
| `cardputer-d2-diag` | `769a492c131789c60d589951050eb4ae9b20ce4108e2dae2c744472758c5ac33` |

Built normally on this branch, the release images differ from `main`'s only because the commit differs: the version string (`0.1.0+g<commit>`) is in the image, and the commit time becomes `__DATE__`/`__TIME__` and the app descriptor's date. That is true of every commit. With those two inputs held equal, the bytes are equal.

## Release-write guard (candidate)

[`scripts/write_guard.py`](../../firmware/cardputer/scripts/write_guard.py) answers one question right before a write: may this file go to this device? It reads files only and touches no device. Nothing runs it yet: adding it to a write procedure is the owner's decision (the runbooks are not changed here). Exit 0 eligible, 1 refused, 2 usage error. JSON on stdout (`"command": "write-guard"`, `ok`, `refusals`, the digests, the classification, the env and its class, the version, the role, whether `--allow-diagnostics-for-player` was given, and `exception` when it admitted the image).

**What it binds,** and refuses unless all of it agrees:

| Input | Checked |
|---|---|
| `--image`: the exact file to be written | an app image (what Launcher installs from the card) or a merged image with a partition table at 0x8000 and the app at 0x10000 (what the runbook writes at 0x0); at most 8 MiB, and nothing after the app (an image padded past it, as `merge-bin --fill-flash-size` writes, is refused, and the refusal says so). Its SHA-256 is recorded. A test image only as a merged image, written to one device. No test image, app or merged, ever goes on a card: a card is tied to no device, and Launcher can install either kind from it [S: [deployment](../deployment.md)]. The guard refuses the test app image; it can't tell a copy to a card from a write to a device |
| `--report`: the build's `image-check.json` | version 1, `failures` an empty list, `test_build` true or false, no duplicate key, an `env`, and an image SHA-256 and size equal to the app's: a report of another build, another env, an earlier build or a swapped file has another digest. Its own SHA-256 is recorded |
| `--revision`: the commit meant to be written | the image holds exactly one version string (`X.Y.Z...+g<commit>`), anywhere in the file, naming that commit (the shorter of the two a prefix of the longer); `.dirty` and `+gunknown` name no commit and are refused |
| the classification | test if the report says so, or if the file holds any of the gate's test markers (`[tandem] test `, `@tandem`, a `-test` version) anywhere, bootloader and padding included, by `image_check.py`'s own lists. A release report over bytes with a marker, or a test report over an app without all three, is refused |
| the env, against the bytes | the test build's env goes with a test image only, every other env with a release image only. A report that names the game over bytes holding either of the diagnostics builds' strings (`Diagnostics: press keys`, `/selftest.sav`, compiled in only with `TANDEM_DIAG`), or names a diagnostics build over an app without both, is refused: one of the two is wrong |
| `--role`, with `--target` and `--test-devices` | `--role designated-test` holds only with the device gate's `target.json` (the device `check` confirmed on the port) and the owner's list of test devices (MACs, one per line, the deny list's format) naming that target's MAC, whatever the image; `--role player` needs neither. Then the policy below |

**Policy** (the owner's, 2026-12-21; `ENV_CLASSES` in the script). Eligible is exit 0; approving the write stays the owner's, outside the tool.

| `env` in the report | `--role player` | `--role designated-test` |
|---|---|---|
| `cardputer` (the game) | eligible | eligible* |
| `cardputer-d2` (the game, compiled content) | eligible | eligible* |
| `cardputer-diag`, `cardputer-d2-diag` (hardware validation, not for play) | refused; eligible only with `--allow-diagnostics-for-player` | eligible* |
| `cardputer-test` (instrumented) | refused, with or without the flag | the merged image only* |
| none, or any other | refused | refused |

\* With the target record and a listed MAC, as every write to this role needs.

- **The designated test device** takes the release images (an HW-REL baseline needs the image a player gets), the diagnostics builds (hardware validation) and the merged test image, written to the device, never through a card.
- **`--allow-diagnostics-for-player`** is the owner's exceptional approval of one write. It is off by default and changes only the diagnostics builds' player cell: never a test image, a report that disagrees with its bytes, or an env the guard doesn't know. When it admits an image, the JSON has `"exception"` and the OK line reads `write_guard: OK BY EXCEPTION: ...`.
- **A new env** goes to no device until `ENV_CLASSES` names it: which devices may take it is a decision first.

**Roles.** Two: `player` and `designated-test`. Every device but the one designated for the test build is a player's device here, the owner's own included; a lab tool maps its own roles onto these two (all but its designated test device to `player`). The role alone admits nothing: for every image, the owner's list, bound to the gate's target record, must agree, so one wrong word on the command line takes neither a test image nor a diagnostics build (without the owner's exception) to a player's device.

**Where the env comes from.** `post_build.py` records every build's PlatformIO env in its report; by hand, `image_check.py --env` does (below). The guard checks it against the bytes instead of trusting it, so a report that names the game over a diagnostics image is refused even when the build really ran in the game's env, as a `cardputer` build with `TANDEM_DIAG` added through `PLATFORMIO_BUILD_FLAGS` does. Each image also names its env in library assert paths (`.pio/libdeps/<env>/`, four times in every env's image), but that records where a build ran, not what it compiled, so the guard doesn't read it.

**Legacy builds** (a report without `test_build`). `main`'s gate (`cf670a9`, PR #36 included) writes neither `test_build` nor `env`, so today every build of `main` is one. The options and what each establishes:

| Option | What it establishes | Cost |
|---|---|---|
| **Refuse** (the guard's rule) | nothing is written on a gate's word that never looked for the hooks | none in the guard |
| **Re-check the build with this checkout's `image_check.py --env <env> --json`** (the supported path) | the same three independent audits as a current build (ELF symbols, link map, image bytes) and the same report, with the env stated; the digest then binds it to the image, and the guard checks the stated env against the bytes as for any report | one command, and the build's ELF and map |
| Classify by the image bytes alone (not implemented) | catches every test image built so far (both strings and the `-test` version are in each), not a future one without them; no ELF or map evidence | a weaker path beside the full one |
| A list of known release digests (not implemented) | exact bytes, but only as good as the list: one more file to keep, with no provenance of its own, and as editable as any other | a maintained list |

The guard refuses, and the re-check is the way through: it gives a `main` build the full gate's assurance and keeps one classifier. **The env on this path is the operator's statement:** the build folder's name, `.pio/build/<env>/`. Without `--env` the report names none, and the guard refuses it. A wrong one can't move an image into a more permissive class: a diagnostics build stated as `cardputer` is refused by its strings, a test build by its markers. `cardputer-d2` stated for `cardputer`, or the reverse, goes unnoticed; the policy treats them alike. The re-check by hand, from the repository root, for a build in `firmware/cardputer/.pio/build/cardputer` (`TOOLS` as in the runbook's session setup), writes a report to pass as `--report`:

```sh
"$TOOLS/platformio/packages/toolchain-xtensa-esp-elf/bin/xtensa-esp32s3-elf-nm" firmware/cardputer/.pio/build/cardputer/firmware.elf > /ABSOLUTE/PATH/TO/EVIDENCE/nm.txt
python3 -I firmware/cardputer/scripts/image_check.py firmware/cardputer/.pio/build/cardputer/firmware.bin --map firmware/cardputer/.pio/build/cardputer/firmware.map --nm-output /ABSOLUTE/PATH/TO/EVIDENCE/nm.txt --env cardputer --json > /ABSOLUTE/PATH/TO/EVIDENCE/image-check-recheck.json
```

**What a write procedure could add** (not applied). In [hardware session 1](../hardware-session-1.md) stage 3's chain, after `backup_ok` and before the digest check, so the digest check stays the last step before the write; `APPROVED_COMMIT` is the commit the owner approved (an unreplaced placeholder is a usage error, exit 2). Name the file once, `N=tandem-game-merged.bin` on its own line, and use `"$EV/$N"` in the guard, the digest check and `write-flash` alike. Check only that file's digest, `(cd "$EV" && awk -v n="$N" '$2 == n' SHA256SUMS | shasum -a 256 -c)`, not `shasum -c SHA256SUMS`, which passes whichever listed file the write names (with no matching line, `shasum` exits 1):

```sh
python3 -I "$FW/scripts/write_guard.py" --image "$EV/$N" --report "$EV/image-check-game.json" --revision APPROVED_COMMIT --role player > "$EV/write-guard-game.json"
```

For the test build on the designated device, with its report copied into `$EV` beside the merged image as stage 2 does for the game's, and the owner's private list of test devices:

```sh
python3 -I "$FW/scripts/write_guard.py" --image "$EV/$N" --report "$EV/image-check-test.json" --revision APPROVED_COMMIT --role designated-test --target "$EV/target.json" --test-devices /ABSOLUTE/PATH/TO/PRIVATE/test-devices.txt > "$EV/write-guard-test.json"
```

with `N=tandem-test-merged.bin`. Before an app image is copied to a card for Launcher, the same first command with `N=tandem-game-app.bin`; a test app image is refused for every role. A diagnostics build on a player's device, only with the owner's exceptional approval of that write: the first command with the diagnostics build's image and report, plus `--allow-diagnostics-for-player`; its OK line then reads `OK BY EXCEPTION`.

**Verification** (2026-12-21, macOS arm64, Python 3.15.2 and 3.9.6, PlatformIO Core 6.2.0):
- **Tests** (`scripts/test_write_guard.py`, 43 tests, on synthetic images built with `test_image_check.py`'s builders and reports from `image_check.py`'s own functions). The policy: every env with each role, as app and merged images, with and without the flag, through the command line; the designated-test role refused for every env without the device records and with a target not on the list; a missing env and eight wrong ones (`null`, empty, another name, upper case, a trailing newline, a leading space, a number, a list), each refused for both roles, with the flag too; a diagnostics image under a report naming either game env (each string alone too, and one in a merged image's bootloader); a diagnostics report over an app with neither string, one of them, or both only in the bootloader; the test env over a release image, and another env over a test image; the exception's JSON and OK line, from the script in its own process; the legacy path end to end (the legacy report, the re-check without `--env`, with `--env` for the game and for a diagnostics build stated rightly and wrongly). And every earlier case, each with the env its build would record: every role; app and merged images, a test app image refused for both roles; swapped, other-env, stale, size-edited, legacy, truncated, malformed, too deeply nested and duplicate-key reports; images padded or appended past their app; each marker alone, markers in a merged image's bootloader and after its app; the commit by prefix, another commit, `.dirty`, `+gunknown`, none or two version strings; trailing newlines in the revision, the report's digest and the target's MAC; missing, non-regular, empty, oversized and non-image files; bad target records and lists, a FIFO for either (run in its own process, so a hang fails the test), a list that isn't UTF-8; usage errors; the script run isolated (`python3 -I`). A crash fails a test rather than erroring it. `test_image_check.py` checks that `--env` is recorded, and only when given.
- **Mutation check** (scratch copies, the tests as the oracle; a mutant counts as killed only if an assertion fails, not on errors): 107 mutants, 103 killed, 4 that keep the verdict but change the JSON, none crashing. 59 are the earlier set again (the one whose mutation this change made the code is dropped), 44 break a condition of the policy, the padding refusal or the unknown class's refusal, and 4 break `image_check.py --env`. Four of the policy's survived a first round and are now killed: the diagnostics strings looked for in the whole file instead of the app, the env shown only when it is text, the legacy refusal without `--env`, and a missing fact that crashed the tests instead of failing them. The 4 that survive keep the exit code and the refusal, because the report's problems already refuse, but they add or relabel a refusal or the class in the guard's JSON, which the write procedure keeps as evidence: the digest comparison run on a report with problems; a test report over markerless bytes labelled unknown instead of test; a report with problems labelled release; the env's check against the test build applied to an unknown class too. A later test pins the class (`unknown`) and the absence of `exception` for a report with problems, and kills the third; reconstructions of the second and the fourth still survive it.
- **Real builds**: the five envs built from clean with fixed version inputs (the version from a one-commit scratch repository, a fixed `SOURCE_DATE_EPOCH`), and `main`'s `cardputer` and `cardputer-diag` (`cf670a9`) built the same way with their own gate; merged images laid out as merge-bin lays them out (assembled in Python: esptool was not run). 32 cases, all as expected. Eligible: the game and D2 for both roles; both diagnostics builds for the designated device, and for a player's device only with the flag (`OK BY EXCEPTION`); the merged test image for the designated device with a listed MAC. Refused: each diagnostics build for a player's device without the flag, merged or as an app image; the test image for a player's device (with the flag and the records too) and as an app image; a diagnostics report edited to name either game env (with the flag too); a game report edited to name a diagnostics build or the test build; a test report edited to name the game; an unknown env; no env; a swapped report; a merged image padded to 8 MiB. Legacy: `main`'s own report refused; its re-check without `--env` refused and with `--env cardputer` eligible; its diagnostics build re-checked as `--env cardputer` refused, even with the flag, and as `--env cardputer-diag` refused for a player's device without the flag, eligible with it and for the designated device. **Deliberate fault:** `cardputer` built with `PLATFORMIO_BUILD_FLAGS=-DTANDEM_DIAG=1`, whose report reads `"env": "cardputer"` and `"failures": []`: the guard before this policy passed it for a player's device (exit 0); now it is refused for both roles by its diagnostics strings.
- **The diagnostics strings** [V]: `Diagnostics: press keys` and `/selftest.sav` each occur once in both diagnostics images and in none of `cardputer`, `cardputer-d2` and `cardputer-test` (`LC_ALL=C grep -c -a -F`), in these builds and in `main`'s.
- **Release images unchanged** [V]: the five envs built from clean with this change and without it, with the same version inputs: every `firmware.bin`, `tandem-test.bin`, ELF, bootloader, partition table and `image-check.json` byte-identical (`cardputer` `9229b07b81ddd8a8e1d368679eb28ee00aa7c36bf7cca67215a821c5225f48a9`, `cardputer-diag` `4f558a8a…`, `cardputer-d2` `afa96252…`, `cardputer-d2-diag` `6a746b18…`, `cardputer-test` `1bb607cf…`); the link maps differ only in PlatformIO's per-library build folder names, which follow the checkout's path. The guard is a separate script that no build runs, and `image_check.py --env` only adds a key to a report made by hand.

**What it can't tell.** A report, list or target record made by hand to agree: nothing is signed, so the checks catch mistakes, not fabrication (as with the [factory backup check](../hardware-session-1.md#wrong-device-protection)). That `--target` is the record the device gate's `check` confirmed on the port: a chain must pass the same `$EV/target.json` to both, as the commands above do; another device's record typed there, with `--role designated-test`, would pass. Whether a merged image's bytes before 0x10000 are the build's bootloader and tables: the runbook's `SHA256SUMS` covers those. A file changed between the guard and the write: the digest check of that one file after it narrows that. A future test build that carries none of today's markers and whose report says release: the gate's ELF and map audits are what keep that out of a release report. A 7-digit commit shared by two commits: the image only records what `git rev-parse --short=7` printed. Where the file goes: a merged test image that passes for the designated device passes the same way before a copy to a card, where no test image may go. Also:
- **Which of the game's two envs built an image:** both go to any device, so the `-d2` version suffix isn't checked.
- **A diagnostics build that has lost both strings,** under a report naming the game, would pass. Under its own env it is refused until `DIAGNOSTICS_STRINGS` follows, so a rewording shows at the first diagnostics write.
- **The hand re-check's map and nm output aren't bound to the image:** a wrong `nm.txt` (another env's ELF, or `nm -C`) is accepted. The image embeds its ELF's SHA-256 at file offset 0xB0, so an `--elf` option could check the ELF and run nm itself. Not added: what the guard decides on is read from the image bytes (the test markers and the diagnostics strings), and a legacy build's own gate already ran its ELF audits on its own ELF.
- **The nm sentinels prove the nm output isn't empty, not that it is complete.** A release ELF linked with a symbol filter that keeps only `app_main` and `__wrap_esp_flash_write` (`-Wl,--retain-symbols-file`) passes the nm-only audit of flash writers, radio and OTA; the map audit and the image bytes still see the test hooks. That takes a deliberate link flag, and refusing it would change `post_build.py`, which runs on every build: not done.

## Measurements

`cardputer` against `cardputer-test`, the same firmware tree as the byte-identity builds above (the test image from a clean build of a later revision that changed only docs), GCC 14.2.0, `xtensa-esp32s3-elf-size -A` on the ELF:

| | `cardputer` | `cardputer-test` | Difference |
|---|---|---|---|
| App image | 740,080 B | 752,432 B | +12,352 B (+1.7 %) |
| Slot (64 KiB-rounded) of the 2 MiB budget | 0xC0000 | 0xC0000 | none; 34,000 B to the next 64 KiB |
| `.flash.text` / `.flash.rodata` | 486,156 / 146,404 | 496,936 / 148,004 | +10,780 / +1,600 |
| `.dram0.data` + `.dram0.bss` (static RAM) | 15,388 + 13,824 = 29,212 | 15,388 + 18,208 = 33,596 | +4,384 B: the session (line buffers, 2,048 B row buffer, encoder), the adapter text 512, small state |
| `_heap_start` (nm) | 0x3FC9B820 | 0x3FC9C940 | the heap starts 4,384 B later |
| Stack bound, `loopTask` (16,384 B stack) | 13,440 B | 13,488 B | +48 B, the loop wrapper's frame; the worst path is still a content load through the TOML parser |
| Stack, the session's own deepest path | | 5,696 B: `afterPass` 80 + `start` 336 + `startScreen` 880 (the 768 B capture buffer) + `DeviceTarget::screen` 4,400 (`Game::screenText` through the engine) | far below the load path |

- **Heap figures from the test build aren't the release build's.** The heap starts 4,384 B later (table), so `heap_total` and `heap_free` read about 4.3 KB lower than a release device's, and `heap_largest` (the largest free block) can differ by more or less than that. Differences between two readings of the same build are comparable; absolute figures are not comparable with a release device's status lines. `mem` reports `heap_start`, so a host can tell which layout it reads.
- **Session stack:** `stack_bound.py` doesn't follow the calls through the `Target` interface (virtual), so on its own it reports 2,896 B from `afterPass` and its `loopTask` bound covers only that. Rooted at each `DeviceTarget` method instead, `screen` is the deepest (4,400 B; `snapshot` 4,240 B) [V tool], so the session's real worst path is the 5,696 B above [I: the sum, by hand]. Plus the loop wrapper's frames, under 6 KB: the 13,488 B load path stays the bound.
- **Heap:** no allocation on the idle path or for `hello`, `key`, `text`, `raw`, `ekey`, `etext`, `frame`, `dump`, `sync`, `mem`, `cues`, `reset` [V by object inspection: `operator new` is reached only through `std::string` and `std::vector` copies]. `screen` while playing copies `Game::screenText()` (one string, about 0.5 KB) and `state` copies a `GameSnapshot`; both are freed before the command's lines go out [V SRC].
- **Idle cost per loop pass [I]:** the release loop already polls the port once a pass; the test build adds a few phase checks, an empty queue check, a `millis()` call and one call frame: tens of instructions against the loop's `delay(5)`. No output when idle. While a command runs, injection proceeds at one controller event per poll or one engine event per pass.
- **Commands:** `xtensa-esp32s3-elf-size -A .pio/build/<env>/firmware.elf` (the test build's is `.pio/build/cardputer-test/tandem-test.elf`); heap start: `xtensa-esp32s3-elf-nm <elf> | grep -w _heap_start`; stack: `python3 -I scripts/stack_bound.py <elf> --toolchain <core>/packages/toolchain-xtensa-esp-elf/bin` (the test ELF needs `xtensa-esp32s3-elf-objcopy --remove-section=.xt.prop` first, as the script's docstring describes; the release figure is the same with or without); roots for the session: `"tandem::cardputer::testhooks::Session::afterPass("`, `"tandem::cardputer::testhooks::Session::start("`, `"tandem::cardputer::testhooks::(anonymous namespace)::DeviceTarget::screen("`, `"...::DeviceTarget::snapshot("`.

## Limitations

- **The test build is not the release firmware.** It has 4,384 B less free static RAM (so its heap starts later and its absolute heap figures read low: [Measurements](#measurements)), another 48 B of stack on the loop path, an image 12,352 B larger and a different version. Code layout and timing differ: a hardware result from it is HW-INST, never release validation. Keep HW-REL for release images.
- **Not covered by the seams:** the TCA8418 hardware, I2C, the matrix and debouncing; the panel's own memory (the dump is the framebuffer before it is pushed); anything before `loop()` starts (setup, the first library scan); the diagnostics build's screens (`cardputer-test` isn't a diagnostics build).
- **Side effects:** `cues` empties a queue the release firmware leaves alone (it fills and stays full there). An injected controller event counts as keyboard activity for the stuck-interrupt watchdog. Injected keys are subject to auto-repeat exactly as real ones (a press is released on the next poll, well under the repeat delay, unless a loop pass stalls).
- **Throughput** of `dump` over the USB Serial/JTAG controller is [?][HW]. In the host test the example's first scene encodes to 8,865 B in 62 chunks (about 12 KB of lines) [V HOST]; a frame with no two equal neighbouring pixels would take about 87 KB of base64.
- **The upload check runs only when the image is built.** With `--disable-auto-clean`, an edited configuration, or an alternate one (`-c`), whose test image was already built and checked is not rebuilt: the post-build check doesn't run, and the upload refusal isn't guaranteed (`-t upload` then uploads as that configuration says [I, not run]). `test_extra_scripts.py` reads only the repository's own `platformio.ini`.
- **CI** still builds the four release envs and expects four engine-guard lines; adding `cardputer-test` is a follow-up for the owner (below). The gate runs on every local build either way.
- One command at a time; a host that stops reading stalls the current command's replies (and a pending `reset`), never the game. A dump goes out no faster than the port drains while 512 B stay free for status lines.

## First hardware run (needs the owner; nothing here has run)

**Never on a player's device, and never as the firmware anyone plays.** Use a designated lab device. Every flash write needs the owner's explicit approval each time, through the same procedure as [hardware session 1](../hardware-session-1.md) stage 3: the wrong-device gate's `check` and the factory backup's `backup_ok` chained before the write, merged image built from `cardputer-test`'s `tandem-test.bin` instead of `cardputer`'s `firmware.bin`, and named `tandem-test-merged.bin` (never `tandem-game-merged.bin`). `pio run -t upload` refuses on this env by design, and `pio debug` loads nothing. **Not refused** by this or any env: `pio run -t erase` (it finds a port by itself and runs esptool's `erase_flash` on whatever device it finds [V platform-espressif32 8.0.0 `builder/main.py`]), `-t monitor`, esptool run by hand, and a `load` typed in a debug session's gdb. Never run them with a device attached unless that is the intended operation. **Never copy a test image to an SD card,** app or merged (`tandem-test.bin`, `tandem-test-merged.bin` or a copy under any name): a card is tied to no device, and Launcher installs from it, either kind [S], on whichever device it goes into. The release-write guard refuses a test image as an app image, but it can't tell a copy to a card from a write to a device: the merged test image passes it for the designated device. A device without a verified factory backup gets session 1's stage 1 first.

1. **Host only:** build `cardputer-test` from a clean tree; record the version (`0.1.0-test+g<commit>`) and the `tandem-test.bin` digest from `.pio/build/cardputer-test/image-check.json`, which must start `"version": 1, "test_build": true` with `"failures": []`.
2. **Write** (approval): session 1 stage 3, with the test build's images.
3. **Boot with the card** (approval to run it and open the port): open the console as in session 1 stage 5. Expect the usual boot banner and status lines with `fw=0.1.0-test+g<commit>` and `reset=` set. Press Enter once (the resync: it ends anything the terminal sent before), then type `@tandem 1 hello` and Enter. Expect `[tandem] test 1 ok hello proto=2 fw=0.1.0-test+g<commit> boot=<the status lines' boot id> reset=<reason> mode=playing up_ms=<n>`. Then `@tandem 2 screen` (the library's rows), `@tandem 3 text 12`, `@tandem 4 sync 20000`, `@tandem 5 state` (`role=gardener`), `@tandem 6 dump` (`ok dump ... hash=` equal to `@tandem 7 frame`'s hash).
4. **Reset:** `@tandem 8 reset`. Expect `ok reset delay_ms=300`, then a new boot banner, status lines with a new `boot=` and `reset=sw`.

**Failure indicators:** no reply to `hello` while status lines still come (the hooks aren't running: check the version); `err - busy` or `line-too-long` (the terminal sends something else: check its line end and local echo); `err - stale` (a line was left unfinished for 500 ms before the next `@`: press Enter before typing a command); a `boot=` change you didn't ask for, `reset=panic`, `task_wdt` or `brownout`, or a `[tandem] last reset:` line (an unexpected reset: keep the log); `err dump changed` every time (frames are still being drawn: `sync` first).

**Recovery:** the test build writes nothing to flash (the flash guard and the gate's flash checks apply to it unchanged) and only the game's saves to the card. To return to the release firmware, write the `cardputer` image by the same approved stage 3 procedure; a device that doesn't boot uses session 1's [recovery path](../hardware-session-1.md#recovery-path).

## Decisions for the owner

- Whether CI should build `cardputer-test` too (and expect five engine-guard lines).
- Which device, if any, may carry the test build. Recommended: one designated lab device, never a player's device.
- Whether the write procedures (session 1 stage 3 first, and any copy of an app image to a card for Launcher) should run the [release-write guard](#release-write-guard-candidate) before the write (recommended; not applied), and which device, by MAC, goes on the private list of test devices.
- Whether a Launcher catalog or the SD tooling should refuse a `-test` version outright (today nothing outside this build checks it; the guard, run before a copy, refuses a test app image but can't tell that a merged test image is going to a card).

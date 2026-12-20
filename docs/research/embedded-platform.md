# Embedded platform: Cardputer ADV firmware build

How the game builds as standalone firmware for the M5Stack Cardputer ADV, what it costs in flash and RAM, how the SD card and FAT behave, and what keeps the firmware safe to run as a guest beside MeshCore under Launcher. Research and builds done 2026-12-10 on macOS (Apple silicon). The keyboard has its own document: [docs/keyboard.md](../keyboard.md).

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved.

## Status

| State | What |
|---|---|
| Implemented | `firmware/cardputer`: PlatformIO project running the real engine; adapter (display, a polled keyboard reader, SD storage on the reviewed `Storage` contract, tick loop, error and notice screens); flash and SD-format guards; post-build image check and audit; a diagnostics build for hardware validation; status lines (heap, stack, frame timing) on the USB console; for hardware sessions, a read-only wrong-device gate, the factory backup check every flash write requires, the SD card check, the card manifest and a status-line summary ([hardware-session-1.md](../hardware-session-1.md)) |
| Automatically validated | Builds of both environments; host tests of key translation, the keyboard reader, SD paths and storage with fault injection, the shared card's refresh and the unmounted-card guard, directory listing for the library, tick timing and the status reporter (85 cases); unit tests of the image check and audit (18 cases), the engine guard (15), the device gate against a fake esptool (67), the factory backup check against a fake esptool and a synthetic 8 MiB flash (79), the SD card check against a fake `diskutil` (37), the card manifest (21) and the status summary (35), counts at `911f512`; targeted mutation checks of the storage, the refresh, the listing, the reader, the timing, every gate, the status reporter, the device gate, the SD card check, the card manifest, the factory backup check and its location rule, and the summary; 12 gate-mutant builds; byte-identical builds (twice in one checkout, once from another checkout and core path); a static worst-case stack bound; a dry run of the session-1 runbook against a fake device; the desktop suite (22 of 22 CTest tests at `911f512`, 2026-12-14; 17 of 17 at `b65cf38`) |
| Interactively tested | **Nothing:** no one has used the firmware on a device |
| Hardware-validated | **Nothing.** No device was touched. A successful build is not evidence that the firmware runs. See [docs/hardware-validation-plan.md](../hardware-validation-plan.md) |

## Chosen stack

| Component | Pin | Why |
|---|---|---|
| PlatformIO Core | 6.2.0 (PyPI, 2026-09-05), in a uv venv under `.cache/` | current release; needs nothing system-wide |
| Platform | `platformio/espressif32 @ 8.0.0` (2026-10-19, tag commit `ec07ac4`) | the official platform supports Arduino-ESP32 3.x since 8.0.0, so the pioarduino fork is not needed |
| Framework | `framework-arduinoespressif32 @ 4.30312.261116` (Arduino-ESP32 3.3.12, `94afccf`) | the maintained 3.3 line; 2.0.17 is end of life, 4.0.0 is three weeks old |
| ESP-IDF libraries | `framework-arduinoespressif32-esp32s3-libs @ 3.3.12`: ESP-IDF **v5.5.5** (`b774170ff46`), lib-builder `6671d0b` (`versions.txt`) | precompiled with the framework |
| Toolchain | `toolchain-xtensa-esp-elf @ 14.2.0+20260121` (GCC 14.2.0) | the platform's pin |
| Tools | `tool-esptool @ 2.50400.0`, `tool-scons @ 4.41101.0` | the platform's pins (esptool runs only to convert the ELF) |
| M5GFX | 0.3.1 (registry; `src/` identical to tag commit `504242a`) | display driver, ADV board data |
| M5Unified | 0.3.1 (registry; `src/` identical to tag commit `fb20bf9`) | board setup; ADV support since `b21936b` |
| M5Cardputer | 1.2.0 by commit `2d4fa6646e4e5b47e0af96214b003aa7b15b8d81` | keyboard with the Fn layer; 1.2.0 is not in the registry (see keyboard.md) |
| IRremote | `arduino-irremote/IRremote @ 4.7.1` | only to satisfy M5Cardputer's unpinned `"IRremote": "*"`, which otherwise resolved to `z3t0/IRremote@5.0.0`; no IR code is linked |
| SD | Arduino-ESP32's `SD` (FatFs R0.15 through the ESP-IDF VFS) | built in; FatFs behaviour verifiable in ESP-IDF source |
| toml++ | v3.5.1, vendored (`third_party/`); configured only by the engine (`engine/src/toml_config.hpp`: header-only off, exceptions off, `<charconv>` for numbers, nesting capped at 6) | the engine's parser; the firmware adds only its include path |

All versions [V] from the installed `package.json` files, `versions.txt`, `pio pkg show` and the GitHub API on 2026-12-10. Registry packages are pinned by version; PlatformIO checks a download against the registry's checksum [S]. M5Cardputer is pinned by commit.

### Alternatives considered

- **Arduino-ESP32 2.0.17 (`espressif32` 6.x).** The lab's MeshCore builds use it. Smaller images, but end of life, ESP-IDF 4.4, GCC 8. Nothing ties the game to the lab's toolchain: under Launcher each app is a separate image.
- **Arduino-ESP32 4.0.0 / ESP-IDF 6.1 (`espressif32` 9.0.0 or pioarduino 61.04.00).** Released 2026-11-19 and 2026-11-30, under the two-week minimum. M5 libraries' support for IDF 6 not established. Launcher's own main branch uses pioarduino 61.04.00 [V] (`bmorcelli/Launcher` `platformio.ini`, 2026-12-10); that does not constrain a guest app.
- **pioarduino 55.03.313 (Arduino 3.3.13).** A community fork; the official platform now covers 3.3.x.
- **Plain ESP-IDF with M5GFX as a component.** More control (sdkconfig: no NVS, no coredump, no PSRAM), but M5Unified/M5Cardputer are Arduino libraries, and the keyboard support would have to be ported. Worth revisiting only if the Arduino layer's costs below become a problem.
- **SdFat instead of SD.** Its own FAT code, outside ESP-IDF; another dependency, and its rename also refuses an existing target. No advantage for this game.

## Build configuration findings

- **`build_unflags` cannot remove the framework's C++ flags [V].** The framework script appends `cpp_flags` (`-std=gnu++2b -fexceptions -std=gnu++2a ...`) as one nested list (`framework-arduinoespressif32/tools/platformio-build.py`, `CXXFLAGS=[load_flags(...)]`), and PlatformIO 6.2.0's `ProcessUnFlags` only removes top-level items (`platformio/builder/tools/piobuild.py`). The engine (`engine/library.json`) and the adapter (`build_src_flags`) therefore add `-fno-exceptions` in their own flags, which come later on the command line and win. Checked in the compile database: the engine compiles with `... -fexceptions ... -Werror -fno-exceptions` [V].
- **C++17 mode pulls in Matter, Bluetooth and Wi-Fi [V, measured].** Built with `-std=gnu++17`, libstdc++ declares `std::string`'s members as extern templates. The precompiled `libespressif__esp_matter.a` happens to define them, the linker takes them from there, and that drags in Matter, Bluetooth and Wi-Fi: **+581 KB flash and +34 KB static RAM** (558,807 → 1,140,327 B flash; 28,076 → 61,980 B RAM). The firmware therefore compiles everything as the framework's `gnu++2a` (C++20). The desktop build keeps the engine to strict C++17; the device build checks that the engine also compiles as C++20 with GCC 14.
- **M5GFX's board autodetection is unsafe here [V].** M5GFX 0.3.1 probes candidate boards' pins before it settles on the Cardputer family. That family's detector senses G5/G6 (the VAMeter's I²C pins) and may run I²C transactions on them; on the ADV with the Cap fitted these are the SX1262's NSS and BUSY. It then **saves the detected board to NVS** (`nvs_set_u32(..., "AUTODETECT", ...)`, `M5GFX.cpp`). `-D BOARD_ID=24` (board_M5CardputerADV) makes M5Unified pass a fixed board, which skips detection and never touches NVS (`detect_config_t::fixed_board`: "Skips detection ... Never saved to NVS").
- **The engine library covers every engine source [V].** `engine/library.json` builds `src/` as a whole, so the firmware compiles the same files as `TANDEM_ENGINE_SOURCES` in `engine/CMakeLists.txt`: 12 when this was checked (framebuffer, game, text, loader, toml_impl, rules, walkthrough, font_6x10, save, layout, draw, keys; in the build directory), 15 at `911f512` with library, cues and sound. toml++'s implementation is in `toml_impl.cpp` only: `loader`, `game` and `walkthrough` define no parser symbols. The firmware defines no `TOML_*` macro, so nothing can mix configurations.

### The real engine on the device

`main` compiles for the device since `6f7c4bc`, which renamed the engine's `quoted()` helper: on the device, `toml.hpp` includes `<chrono>`, which in libstdc++ 14's C++20 mode pulls in `<iomanip>`, and argument-dependent lookup then picked `std::quoted` for every `quoted(std::string)` call (13 errors in `loader.cpp` at `6d97dfe`) [V]. The desktop's C++20 check now force-includes `<iomanip>`, `<chrono>` and `<sstream>`, so the same class of clash fails there too.

## Review round 1: what the adapter does

The contract changes of review round 1 (`docs/reviews/2026-12-10-round-1.md`, merged in `e4f85af`) were adopted on branch `fix/firmware-contract-1`, merged in `3ac50f8`.

| Change | Adapter |
|---|---|
| `Storage::read(path, maxBytes)` → `ReadResult{Ok, Missing, TooLarge, Failed}`, size checked before reading | `SdStorage::read` implements it: `fstat` first, refuses anything over the caller's limit or the adapter's 64 KiB ceiling; ENOENT is Missing, everything else Failed |
| `write()` true only once durable | checked `write`, `fsync` (`f_sync`) and `close` (`f_close`) |
| slot files `<adventure>/slot0/<role>.sav` and `slot1/` under the saves root | saves root is `/sd/tandem/saves`, so `/sd/tandem/saves/<id>/slot0/<role>.sav` |
| `bool Game::resetProgress()` | not called by the adapter: the engine's Escape menu offers Restart and Choose another role |
| bare `` ` `` is Escape outside text entry; `;` `.` `,` `/` move and page | the adapter passes them as typed characters and Fn + `` ` `` as Escape (host-tested) |
| content loading recurses once per nesting level, capped at 6 | loop task 16 KB; static worst case in [Stack](#stack) |
| content limits: `adventure.toml` 8 KB, role files 24 KB, plus count budgets | enforced by the engine through `maxBytes`; the `ev=boot` status line reports the heap after the frame, `ev=start` and `ev=slow` after loads, and the diagnostics build measures a real load [HW] |
| toml++ v3.5.1 with `<charconv>` for numbers | sizes below; the stringstream/locale path is gone (about 3 KB of stream code remains) |
| present at most about 30 fps | the loop renders and pushes at most every 33 ms |

## Review 2: findings and fixes

Two independent reviews of the firmware at `3ac50f8`; branch `fix/firmware-review-2`.

| ID | Finding | Fix | State |
|---|---|---|---|
| C1 | Saves were never written on a card prepared per the plan: `SdStorage` created directories only below its root, and nothing created `/sd/tandem/saves` | `SdStorage(mount, root)` creates every missing directory from just below `/sd` down to the file | [V] host tests, red then green; [HW] |
| C2 | The library's TCA8418 reader can lock up (edge-triggered flag cleared after `INT_STAT`) and loses releases on FIFO overflow (one event per update) | own polled reader: drain the whole FIFO every pass, clear the status that was set, release all keys on overflow, set the chip up again if INT stays low ([keyboard.md](../keyboard.md#our-own-reader)) | [V] against a fake chip; [HW] soak |
| C3 | The first tick after an error-screen retry underflowed | time read after the keys; `tickDelta` clamps to 0–1,000 ms | [V] host tests |
| C4 | G5 could pulse low when switched to output | `gpio_set_level(5, 1)` before `pinMode` | [V] code; [HW] logic probe optional |
| C5 | A crash in loading content could become a reboot loop | after a panic, watchdog or brownout reset: a notice and a key before loading; diagnostics always wait for a key before writing | [V] code; [HW] |
| C6 | Plan gaps | card pulled mid-game, battery only, USB unplugged, brownout, keys during start, a typed `reset` for the software-reset check, corrected stack expectations, the flash-mode note | docs |
| G1 | Flash writers below the `esp_flash` API not gated | ROM write/erase/unlock names, `SPIWrite`-style names and the status-register setters forbidden in the ELF; chip-driver symbols may be referenced only from the flash libraries | **Build** [V, mutants B1–B3] |
| G2 | Nothing gated SD formatting | `f_mkfs` wrapped to a stub returning `FR_DENIED`, in `GUARDED` and forbidden in the ELF | **Build** [V, mutants E, E2] |
| G3 | The image check missed Launcher's merged-image test | fail on AA 50 at 0x8000 or an image too short to test | **Build** [V, unit tests and the reviewer's `aa50.py`] |
| G4 | The audit said the chip driver is reachable only through the gone API: wrong at boot | corrected under [Hazard symbol audit](#hazard-symbol-audit); owner note in the plan | docs |
| G5 | `nvs_flash_init_partition`, secure NVS init and `EEPROMClass` not forbidden; the rollback hook not checked | forbidden; `verifyRollbackLater` must be defined by `flash_guard` | **Build** [V, mutants D, D2, G, I] |

## Sizes

**Update (2026-12-14): `main` at `911f512`** (PR #16's merge commit), version `0.1.0+g911f512`, clean tree. PR #16 changed no engine, firmware source or `platformio.ini`, so the sizes are those of `e3cae1a`: game 724,000 B, diagnostics 730,896 B (0xC0000 slots); static RAM 29,196 / 29,252 B; static stack bound 13,408 / 13,888 B. Two clean builds at two paths (two worktrees, the second with a library tree copied from the first and its engine link removed), with a copy-on-write copy of the one PlatformIO installation as the core directory, were byte-identical (`firmware.bin`, `firmware.elf` and the merged images of both environments); the first downloaded its libraries afresh. The same day, a clean build of `e3cae1a` (with the libraries the first build had just downloaded) reproduced its recorded Mac digests below, so on this Mac the toolchain and the pinned libraries still produce the recorded images [I]. The engine is 107,638 B of the game image's flash (the `libengine.a` input sections in `.flash.text` and `.flash.rodata` of the link map; toml++'s implementation 48,071 B, the loader 24,123 B, the game 18,020 B, saves 7,503 B, the library 3,346 B, the rest under 2.1 KB each) [V]. Mac (Apple silicon) SHA-256 at `911f512`:

| Build of `911f512` | Game | Diagnostics |
|---|---|---|
| `firmware.bin` | `d662bdd30f0bb7e301434b32e4480aba52072f7eac930bd18bddb3e91039080d` | `af1a7d404a98701ff687a8b9fd5f6236a8aa2d0463dc07c9bd56234314753120` |
| merged image (0x0; 0xC0C20 and 0xC2710 bytes) | `2860594b10f150bfcb84e9ec608574511b49ff0b9791b1d6a9cc3d5edec7684f` | `0cc6cff8df150644df69556f5eda11b43a738f1fc08675f51c6447eca94fda88` |

These apply to `911f512` only; any later commit, a docs-only merge included, has its own (the version string names the commit). Nothing here has run on a device.

**Update after the merge (2026-12-12): `main` at `e3cae1a`** (PR #14's merge commit), version `0.1.0+ge3cae1a`, clean tree. The game image is 724,000 B and the diagnostics build 730,896 B, both in a 0xC0000 slot, the same sizes as the closeout record at `6bf87de` ([closeout review](../reviews/2026-12-11-closeout.md#verification-after-the-reviews-fixes-6bf87de)). Digests differ per commit and per host:

| Build of `e3cae1a` | Game `firmware.bin` SHA-256 | Diagnostics `firmware.bin` SHA-256 |
|---|---|---|
| Mac (Apple silicon), the README's worktree invocation, two clean builds at two paths (a worktree and a clone), byte-identical including `firmware.elf`, 2026-12-12 | `c205c7184b2b3c43376f4a35e471b995d9456e97783a6c8aaaa8b223649f93f5` | `a4fedfcfdef11475e1d522573f83b02ec2538d7e9a79ace5bc0ab3ce9d208899` |
| CI, Linux, push run [49030664806](https://github.com/skwid138/tandem/actions/runs/49030664806) (its clean rebuild of the game was byte-identical) | `244d0c10afd47088ccf51e2f51074d40a4ae281dac45649bdab39b1551e04e16` | `42e7c4225186a1e5405792fdd69ee9de6314c0bf7e0edd4ebd2506daa8436b4b` |

Both builds' guard lines name the checkout's own engine. The PR head `896ba08` was never built locally; its CI digests and the `6bf87de` digests don't apply to `e3cae1a`, and neither applies to a later commit. The image for a hardware session is built clean at the commit the owner chooses, in that session's stage 2. Nothing here has run on a device.

**Update after review round 4 (2026-12-11):** the game image is 723,472 B and now takes a 0xC0000 slot: it grew past 720,896 B, the 0xB0000 boundary, by 2,576 B. The diagnostics build is 730,368 B, still in 0xC0000. Both fit the 0x200000 budget with 1.25 MiB to spare. The static stack bound is unchanged (13,408 B game, 13,888 B diagnostics), because the worst path is still the retry into a library rescan, not a save. These sizes are from builds of the integration branch after review round 4 ([record](../reviews/2026-12-11-round-4.md)). The table below is the round-3 record.

Commit `c5a8abb` (branch `fix/5-review-3`: `integration/round-2` at `2bfbdee`, which has the engine's #1 to #4 and the firmware's retry and library, plus review 3's fixes), version `0.1.0+gc5a8abb`. The commits after it change only the stack tool and documents. "Image" is `firmware.bin`, what Launcher installs. "Slot" is the image rounded up to 64 KiB. "Static RAM" is `.dram0.data + .dram0.bss`. IRAM code is 67,072 B [V, measured].

| Environment | Image (B) | Slot | Static RAM (B) | `.flash.text` / `.flash.rodata` (B) |
|---|---|---|---|---|
| `cardputer` (the game) | 716,944 | 0xB0000 (704 KiB) | 29,196 | 466,264 / 143,172 |
| `cardputer-diag` | 723,776 | 0xC0000 (768 KiB) | 29,252 | 472,380 / 143,876 |

SHA-256 (`firmware.bin`, then `firmware.elf`):

- `cardputer`: `11a52e0a2b1a955e32d82a37459a6218cd0046a6682ba151165b9bb3fe350dc2`, `09652eed435c722fc1800212a07a084cde75d2ed5926ecc23bbadd40116042ee`
- `cardputer-diag`: `3adc690110223630a5e97c721db84f0f7e7e58f47eb6d49e29f675ede9479ab8`, `4f4a2a1eac4f6be9833461e03dcc128343632e2c0e26a4e4f79112ee2d73f4a3`

For a standalone install (the [session-1 runbook](../hardware-session-1.md), stage 2), the merged images made with `merge-bin --flash-mode keep --flash-freq keep --flash-size keep` at the same commit [V]:

- `cardputer`: 782,480 B, `06af7bec8d0966cba4904ea520bdc75e303241d3bc04e9ab27099b5c641ac29f`
- `cardputer-diag`: 789,312 B, `ebbd65d9c90ef2663fd4fbf1829de2bbbafb3b3ae1c75f81c9158bd78a29961a`
- their parts: `bootloader.bin` `883bb1e4765f12902e56b4bb901d0504df2ea2396bba8d79a7b29ae87d4b3658` (the framework's `bootloader_qio_80m.elf` in a DIO, 80 MHz, 8 MB header), `partitions.bin` `1d9cca96de0fe07ad7fc0648b9878ddecd9ce565e38b589ad20fea698ed4c80c` (`default_8MB.csv`), `boot_app0.bin` `f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0`

Every commit has its own digests, because the version string is in the image.

- **The status lines cost** 1,424 B of image and 704 B of static RAM against `b65cf38` (the reporter's 448-byte line buffer and the two kept samples), plus 1,792 B of heap for the 2 KB USB transmit buffer. IRAM is unchanged [V].
- **Earlier records,** each reproduced the same way: at `31cba23` (#5, before the engine's #1 to #4) the game was 708,208 B (`d8f7ee79…`) and the diagnostics build 714,256 B (`90dd3065…`); at `80ca2a0` (the firmware's retry before its rebase onto `12ff054`) 711,984 B and 717,968 B; at `6b9740f` (with the library) 716,576 B and 723,392 B. Review 3 added 368 B of image and 88 B of static RAM (the boot id, the reset reason, a 512-byte line buffer). The growth comes mostly from the engine (error recovery, derived clues, the library); the firmware's own parts are small: the shared card, its guards, the listing, and a library-scan measurement in the diagnostics [I: not measured apart]. The diagnostics image now rounds up to a 0xC0000 slot, still far within 0x200000.

- **Slot budget:** both fit 0x200000 with at least 1.25 MiB to spare; the image check and the hazard audit pass with no failures [V].
- **The engine costs 93 KB of flash** in the link map: toml++'s implementation 48 KB, the loader 24 KB, the game 9 KB, saves 5 KB, the rest under 4 KB each [V].
- **toml++'s number parsing:** with `<charconv>` the stringstream/locale path (about 170 KB in the earlier probe builds) is gone; floating-point `from_chars` costs 21 KB, and about 3 KB of stream code remains linked [V].
- The game image is 848 B smaller than at `14b795d`: FatFs's formatter is no longer linked, and the new reader and notices add a little.
- Earlier configurations, for the record: the adapter with the placeholder engine was 583,744 B (`568b858`); a toml++ v3.4.0 probe cost about 262 KB with the stringstream path and 70 KB with `TOML_FLOAT_CHARCONV=1`.

### Where the bytes go (`cardputer`)

M5GFX 121 KB (of which fonts 18 KB), the engine 93 KB, merged string constants from all objects 67 KB (the map lists them under `main.cpp.o`, the first object; the adapter's own code is about 2 KB), newlib 63 KB (printf/scanf family), M5Unified 50 KB, Arduino core 36 KB, libstdc++ 33 KB (of which `from_chars` 21 KB), FatFs 19 KB, core dump 15 KB, NVS 11 KB (linked, never initialised) [V, from the link map]. Possible later savings, none needed now: a smaller font set in M5GFX, no core dump (needs a custom ESP-IDF build).

## Display

- ST7789V2, 135 × 240 panel used in landscape, on **SPI3_HOST**, 3-wire, 40 MHz write, 16 MHz read; offsets 52/40, inverted, backlight on G38 [V] (M5GFX 0.3.1 `esp32s3_board_data.hpp`, `cardputer_adv`). The SD card uses SPI2, so display and SD never share a bus.
- **Rotation: 0, not 1.**
  - **Why** [V M5GFX 0.3.1: `esp32s3_board_data.hpp` `cardputer_adv`, `Panel_LCD.inl`]: M5GFX gives this panel a rotation offset of 1, and `Panel_LCD::setRotation` uses `(r + offset) & 3`. So `setRotation(0)` is landscape, and `setRotation(1)`, the value in M5Cardputer's examples, is a portrait 135 pixels wide. The 240 × 135, offset-0 entry for this board in `M5GFX.cpp` belongs to its desktop (SDL) build only.
  - **History:** the firmware set 1 until 2026-12-19. The first hardware session found the picture turned and clipped to about 22 characters a line, with a frame push of about 7.8 ms instead of 13–15 ms [HW: observed on the device, 2026-12-19; the log and photographs are kept privately].
  - **Not yet confirmed on the device:** whether 0 or 2 (the same landscape turned 180°) is the right way up [HW].
  - **Check:** every status line reports the panel's size (`disp_w`, `disp_h`), and `status_summary.py` treats anything but 240 × 135 as a problem.
- **Byte order [V].** The engine's frame is host-order RGB565 (little-endian on the ESP32). M5GFX treats a `const uint16_t*` as already byte-swapped (`swap565_t`) unless `setSwapBytes(true)` (`LGFXBase.hpp`, `create_pc(const uint16_t*, bool swap)`). The adapter passes `const lgfx::rgb565_t*`, so M5GFX converts while it sends; no global state is involved.
- **Cost per full frame [I].** 64,800 bytes at 40 MHz is 12.96 ms of SPI time at least. With conversion, M5GFX streams through its own buffers instead of one DMA transfer (`Panel_LCD::writeImage`), so the CPU is busy for about the same time [I]. The engine redraws only when `needsRender()` says so (ADR-0002). If a measurement shows a need, the adapter can convert strips into a byte-swapped DMA buffer and overlap conversion with transfer [HW: measure first].
- **Rate:** the loop renders and pushes only when the engine asks (`needsRender()`), and at most every 33 ms (about 30 fps), because the typewriter can ask on nearly every tick.
- **Memory:** the frame (64,800 B) is allocated once at startup. The adapter checks the largest free block first and shows an error screen instead of aborting if it is too small.

## SD card

- **Pins [V]:** SCK G40, MISO G39, MOSI G14, CS G12, on Arduino's `SPI` object, which is SPI2 (FSPI) on the ESP32-S3 (`esp32-hal-spi.h`: `#define FSPI 0 // ... S3 - SPI 2 bus`). `SPIClass::begin()` does not attach CS as hardware CS; the SD driver drives G12 itself [V] (`SPI.cpp`, `sd_diskio.cpp`). Matches the lab's pin map and M5Unified's `_pin_table_sd` [V].
- **Shared with the Cap LoRa-1262's SX1262 [V lab reference]:** SCK/MOSI/MISO shared, radio NSS on G5. `setup()` drives **G5 high before `SPI.begin()` and any SD access**, so the radio ignores the bus and leaves MISO to the card [I: usual SPI-slave behaviour, not checked in the SX1262 datasheet]. The firmware never touches G3 (radio reset), G4 (DIO1), G6 (BUSY) or the Cap's I²C expander at 0x43 [V, code]. With the board fixed, M5Unified/M5GFX touch only the display pins (G33–G38), the internal I²C bus (G8/G9, keyboard at 0x34), G0, G10 (battery ADC), G21 (LED) and G46 on the ADV [V, source reading]; they never write 0x43 for this board. Speaker, microphone, IMU and RTC are disabled, so the ES8311 and BMI270 are not addressed [V, `M5Unified.inl`]. G5 high is harmless without a Cap [I].
- **Frequency:** 10 MHz rather than M5Stack's example 25 MHz: the Cap adds load to the shared lines and content files are a few KB [I]. [HW] confirm reliable reads and writes.
- **Mount [V]:** `SD.begin(12, SPI, 10 MHz, "/sd", 2, false)`. Two file slots, because each costs a 4 KB buffer at mount and the game never has more than one file open. The last argument is `format_if_empty`, which stays false, so an unreadable card is reported and never formatted (`SD.cpp`, `sd_diskio.cpp`: `f_mkfs` only if `format_if_empty`). As a guarantee, `f_mkfs` is wrapped to a stub that refuses (`FR_DENIED`) and counts; the status lines report `formats_refused` [V, mutant E2]. No card-detect pin exists [V lab]; a missing or pulled card shows up as a failed mount or failed reads. FAT12/16/32 only: ESP-IDF's FatFs is built with `FF_FS_EXFAT 0` (`ffconf.h`), so an exFAT card (most SDXC cards out of the box) will not mount [V]. Long file names are on (`FF_USE_LFN 2`, 255 characters, buffer on the stack) [V].
- **Layout:** content in `/sd/tandem/adventures/<dir>/`; saves in `/sd/tandem/saves/<id>/slot0/<role>.sav` and `slot1/` (the engine writes `<id>/slot<n>/<role>.sav` relative to the saves root, where `<id>` is the adventure's `id`). The diagnostics build writes only under `/sd/tandem/saves/_diag/`, which no adventure id can name. Each `SdStorage` has the mount point (`/sd`) and a root below it, and a write creates every missing directory from just below the mount point down, so a card needs only the content [V, host tests]. `joinSdPath` refuses absolute paths, `..`, `.` and backslashes (FatFs treats `\` as a separator), so nothing outside `/sd/tandem` is read or written [V, host tests]. Reads check the size with `fstat` before reading and refuse anything over the caller's limit or the adapter's 64 KiB ceiling, so an oversized file never costs RAM [V, host tests].
- **Errors:** before a game exists, no card or no `adventure.toml` shows the adapter's own screen, which waits for any key and retries (each attempt remounts). Neither path can reboot [V, code; HW confirm]. Once the game runs, the engine's error screen handles the rest (below).
- **Listing for the library (#2) [V code, host tests; HW].** `SdStorage::listDirectories` uses `opendir`/`readdir`/`closedir` and `stat` through the `FileIo` seam. An entry counts only if `stat` says it is a directory, never by `d_type`. It stops at the first directory past the limit (TooMany, no names). ENOENT is Missing; anything else (a bad path, a file, an unmounted card, a `readdir` error, which FatFs reports by setting `errno` [V ESP-IDF v5.5.5 `vfs_fat.c` `vfs_fat_readdir_r`], or a failed `stat`) is Failed, never a partial list. The game starts in library mode with the content root `/sd/tandem/adventures`; the engine sorts by name, skips hidden names and caps the library at 16. On the device, FatFs's `f_readdir` lists neither `.` nor `..`, and macOS's `._*` files on the card are files, not directories [I].
- **Retry and remount (#1) [V code, host tests; HW].**
  - **Remounts:** the engine calls `Storage::refresh()` on the content and then on the saves storage on Enter at its error screen, and on the saves storage once before the next save after a failed one. Both `SdStorage` instances hold one `SdCard`, whose `remount()` is `SD.end()` then `SD.begin(..., format_if_empty = false)`, with G5 driven high first. `SD.begin()` returns at once while a card is mounted (`SD.cpp`), so a stale mount has to be ended first. Mounting is `f_mount(fs, drv, 1)`, which reads the boot sector and writes nothing; unmounting is `f_mount(NULL)` (`sd_diskio.cpp`). An Enter remounts twice; each remount frees and reallocates the FatFs buffers (about 13 KB) [I: watch `heap_largest` after many retries].
  - **Fail-closed while unmounted:** with nothing mounted at `/sd`, ESP-IDF's VFS answers every `open` with ENOENT (v5.5.5 `vfs.c`, `esp_vfs_open`, lines 933–939). That would read as Missing, and a role whose saves read as missing starts over and later overwrites its slots. So while the card isn't mounted, `SdStorage` returns Failed for every read and false for every write, before any file call. Otherwise only ENOENT is Missing; FatFs's disk errors arrive as EIO or ENODEV (`vfs_fat.c`) and are Failed.
  - **Open [HW]:** which errno a *stale* mount (a card pulled without a remount) gives. FatFs may answer a lookup from its cached directory sector; validation plan stage 5c records it.

## FAT persistence semantics (for ADR-0004)

Sources: ESP-IDF v5.5.5 (`b774170ff46c393eeb5e495ea37936038d3f4f4f`), `components/fatfs/src/ff.c` (FatFs R0.15, `ffconf.h` revision 80286) and `components/fatfs/vfs/vfs_fat.c`; Arduino-ESP32 3.3.12 `libraries/SD/src/sd_diskio.cpp` and `libraries/FS/src/{FS.h,vfs_api.cpp}` [V].

- **Rename never replaces [V].** `f_rename` looks up the new name first: if it exists, the result is `FR_EXIST`. `vfs_fat_rename` passes that on as `EEXIST` and does not unlink anything. So write-then-rename needs "delete, then rename", with a window in which no save file exists. The belief in ADR-0004 is confirmed.
- **Rename has its own unsafe window [V].** `f_rename` registers the new directory entry, then removes the old one, with the comment "Start of critical section where an interruption can cause a cross-link". A power cut there leaves two names on one cluster chain.
- **Opening with truncation empties the file at once [V].** `open(O_WRONLY|O_CREAT|O_TRUNC)` becomes `FA_CREATE_ALWAYS` (`fat_mode_conv`). `f_open` then sets the directory entry's size and start cluster to 0 and frees the old cluster chain straight away (`remove_chain`, which writes the directory sector and FAT sectors as it moves its window). From that moment until `f_sync`, the slot on the card is empty or partial.
- **What `fsync` and `close` guarantee [V].** `fsync()` → `f_sync`: writes the file's cached sector, then updates the directory entry (size, start cluster, time), then `sync_fs` writes the FAT window and, on FAT32, the FSInfo sector, then issues `CTRL_SYNC`. `close()` → `f_close`, which calls `f_sync` first. Both return -1 with `errno` on failure. In Arduino's SPI SD driver every sector write waits for the card to finish and checks its status with CMD13, and `CTRL_SYNC` waits until the card is no longer busy. So once `fsync` returns 0, every sector of the save has been accepted by the card. The adapter's `SdStorage::write` checks `write`, `fsync` and `close`. Arduino's `File::flush()` (which does call `fflush` and `fsync`) and `File::close()` return `void`, so a failure would go unnoticed; that is why the adapter uses POSIX calls.
- **FAT copies don't help recovery [V].** FatFs writes each FAT sector to both FAT copies but reads only the first, and repairs nothing.
- **Not supported [V]:** `FF_FS_LOCK 0` (no file locking; one task accesses the card), `CONFIG_FATFS_IMMEDIATE_FSYNC` unset (data reaches the card only on `fsync`/`close`).

### Power-loss failure modes

| When power is lost | Effect | |
|---|---|---|
| while writing a slot's data | that slot torn or empty; its CRC fails; the other slot is intact | [I from V] |
| after truncation, before `f_sync` | slot empty (size 0); clusters allocated but unreferenced (lost space, harmless) | [I from V] |
| during a directory-sector write | the two slot files' directory entries are very likely in the same 512-byte sector (same directory, 32-byte entries plus long-name entries), so a torn sector can damage **both** entries | [I] |
| during a FAT-sector write | chains of other files sharing that FAT sector can break | [I] |
| inside the card | SD cards don't promise atomic sector writes; a cut during programming can damage other data in the same flash block | [S] SD card vendors; [?] for any given card |

### Recommendation

**Confirm ADR-0004's decision**: two alternating slots with a sequence number and CRC, no rename. The source shows rename cannot replace a file and adds its own cross-link window, while two slots only assume that a write may tear.

**Amend it in two small ways** (both adopted in review round 1: slots in `slot0/` and `slot1/`, and a `write()` that is true only once durable):

1. **Put the two slots in different directories.** Then their directory entries are in different sectors, and a torn directory-sector write while saving one slot cannot damage the other's entry [I]. The FAT sector stays shared, which is the residual risk.
2. **Record that a save is complete only after `fsync` succeeds**, and that the engine shows a save failure rather than assuming success (the adapter's `write()` returns false on any failed step).

Optional, only if hardware testing shows lost saves: pad save records to a fixed size and let the SD storage overwrite an existing slot in place when the size matches (no truncation, so no FAT changes after the first save). This needs no change to the `Storage` contract.

ADR-0004's residual-risk paragraph stays accurate. Desktop tests remain evidence about the logic only; SD durability needs the hardware pull-the-power test in the validation plan [HW].

## Guest under Launcher: requirements and how they are met

Requirements from the coordinator's deployment research (Launcher at `bmorcelli/Launcher` `4b06de6`). "Build" means the build fails if the requirement is broken.

| # | Requirement | How | State |
|---|---|---|---|
| 1 | App-only `.bin`: magic 0xE9, no partition table, ESP32-S3, 8 MB header, appended SHA-256, unsigned | `scripts/image_check.py` after every build: magic, chip id 9, flash-size code 3 (8 MB), first segment in DROM (an app, not a bootloader or merged image), app-descriptor magic, checksum, appended SHA-256 recomputed, nothing after it (no signature block), no AA 50 at 0x8000 (Launcher's merged-image test) and long enough for that test | **Build** [V] |
| 1 | No secure boot, flash encryption or anti-rollback | `CONFIG_SECURE_BOOT`, `CONFIG_SECURE_FLASH_ENC_ENABLED` and `CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK` are unset in the libs' `sdkconfig.h` | [V] |
| 1 | Merged image only for standalone test flashing | Not produced by the build. The command to make one is in `firmware/cardputer/README.md`, labelled never for Launcher | [V] |
| 1 | No PSRAM | The libs are built with PSRAM support, but `CONFIG_SPIRAM_BOOT_INIT` is unset: Arduino's `psramInit()` tries, logs "PSRAM init failed!" and continues | [V]; [HW] confirm boot |
| 2 | Slot (size rounded up to 64 KiB) ≤ 0x200000 | `custom_app_slot_budget`; the check fails the build above it and renames the image `firmware.bin.rejected` | **Build** [V, mutation] |
| 3 | No NVS writes or erases | `nvs_flash_init` is wrapped to a no-op, so Arduino's `initArduino()` never initialises or erases NVS (it erases the whole partition on `NO_FREE_PAGES`/`NEW_VERSION_FOUND`, `esp32-hal-misc.c`); M5GFX's NVS write is skipped by the fixed board; `nvs_flash_init_partition*`, `nvs_flash_secure_init*`, `Preferences` and `EEPROMClass` may not be linked; no Wi-Fi or Bluetooth | **Build** [V, mutants A, D, D2, I] |
| 3 | No otadata or boot-partition changes | The libs set `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`, so `initArduino()` would mark a `PENDING_VERIFY` app valid (an otadata write). The firmware overrides Arduino's weak `verifyRollbackLater()` to skip that, and the audit checks that the override is the linked one | **Build** [V, mutant G]; runtime [HW] |
| 3 | No flash writes below the API | ROM write/erase/unlock routines, `SPIWrite`-style names, `esp_flash_set_protected_region`/`_set_chip_write_protect`/`_set_io_mode` and `esp_flash_init` may not be linked; `esp_flash_default_chip`, `esp_flash_chip_*`, `memspi_host_*` and `spi_flash_hal_program/erase*` may be referenced only from libspi_flash, libhal, libespcoredump, libesp_partition, libapp_update and Arduino's `Esp.cpp`. One write remains possible at boot: the QE bit (see the audit below) | **Build** [V, mutants B1–B3]; QE [HW] |
| 3 | No OTA, SPIFFS, LittleFS or FAT on flash; no raw flash or partition writes; don't erase the coredump | All seven ESP-IDF flash write/erase entry points (`esp_flash_write`, `_write_encrypted`, `_erase_region`, `_erase_chip`, `esp_partition_write`, `_write_raw`, `_erase_range`) are linked to stubs that refuse and count (`-Wl,--wrap`, `src/flash_guard.cpp`). The libs enable core dump to flash (`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH`), so a crash would erase and write a coredump partition; the stubs stop that too. The status lines report how many writes were refused (`flash_refused`) | **Build** [V]; runtime [HW] |
| 4 | Mount without formatting; only `/tandem`; error screen, never a reboot loop | see [SD card](#sd-card); `f_mkfs` refused at link time; after a crash, watchdog or brownout reset a notice waits for a key before content is loaded | **Build** for formatting [V, mutant E2]; the rest [V] code and tests; [HW] |
| 4 | G5 high before SD access; never G3, G4, G6; never I²C 0x43 | see [SD card](#sd-card); pins checked against the lab's hardware reference | [V] code, source reading; [HW] logic probe optional |
| 5 | Boot behaviour under Launcher | Per the coordinator's Launcher research [S]: Launcher's bootloader starts Launcher on power-on and deep-sleep wake; resets and crashes restart the game. The game does not change otadata, so it cannot change that. An "exit to Launcher" (a short timed deep sleep) is not implemented; propose it for the engine/adapter only after the boot behaviour is confirmed | [?][HW] |
| 5 | Bootloader compatibility | The image is built with ESP-IDF 5.5.5; Launcher's bootloader is whatever its installed version built. App image format compatibility is expected [S] | [HW] |
| 6 | Version `X.Y.Z+g<commit>` on screen and serial; USB serial console kept | `scripts/version.py` (`.dirty` if the tree has changes); shown on every adapter screen and in each boot-report line; `ARDUINO_USB_CDC_ON_BOOT=1`, `USB_MODE=1` (USB-Serial/JTAG), `Serial.begin(115200)` | [V] code; [HW] |

### Hazard symbol audit

Run on every build by `scripts/post_build.py`, results in `.pio/build/<env>/image-check.json`; by hand with `python3 -I scripts/image_check.py <bin> --map <map> --nm-output <nm.txt> --json`. Two checks:

1. **Link map (`-Wl,--cref`):** each wrapped function must have no callers left and its `__wrap_` stub must come from `flash_guard`. For the record, the callers the stubs intercept (from the mutation runs): core dump, NVS, OTA (`esp_ota_ops.c`), `esp_partition`, `bootloader_flash.c`, and Arduino's `Esp.cpp` (`ESP.flashWrite` and friends).
   The map audit also allows references to the flash chip driver (`esp_flash_default_chip`, `esp_flash_chip_*`, `memspi_host_*`, `spi_flash_hal_program/erase*`) only from the flash libraries listed above, and requires `verifyRollbackLater` to be defined by `flash_guard`.
2. **Final ELF (`xtensa-esp32s3-elf-nm`):** none of the real flash write/erase functions, the ROM flash writers (`esp_rom_spiflash_write*` except `_write_enable`, `_erase*`, `_unlock`, `_clear_bp`, `SPIWrite`, `SPIErase*`, `SPIUnlock`, `SPI_Write_Encrypt*`), the status-register setters (`esp_flash_set_protected_region`, `_set_chip_write_protect`, `_set_io_mode`), `esp_flash_init`, `nvs_flash_init`/`_init_partition*`/`_secure_init*`/`_erase*`, `f_mkfs`, `esp_ota_begin/write/end/set_boot_partition`, `esp_core_dump_image_erase`, Wi-Fi or Bluetooth start-up, SPIFFS/LittleFS/wear-levelled FAT, `UpdateClass`, `Preferences`, `EEPROMClass`, or Matter (`esp_matter`, `chip::`) may be linked.

Result for both environments: no failures [V]. Still linked, reported and harmless: `esp_ota_mark_app_valid_cancel_rollback` and friends (Arduino's rollback check, skipped; its otadata write would hit the stubs), `nvs_set_u32` (M5GFX's skipped autodetect path; NVS is never initialised), `esp_rom_spiflash_write_enable` (a ROM address). The flash chip driver's write functions (`spi_flash_chip_generic_write` and similar) remain in the image behind the driver table.

**Correction (review 2, G4): one flash write can still happen, at boot [V].** `esp_flash_init_main` (ESP-IDF v5.5.5 `esp_flash_api.c`) calls the chip driver's `set_io_mode` before the app runs. The image header says DIO (PlatformIO writes `dio` for a `qio` board: `_get_board_flash_mode` in the platform's `main.py`), but the precompiled libraries run QIO (`qio_qspi`, `CONFIG_ESPTOOLPY_FLASHMODE_QIO`). In QIO mode, `spi_flash_common_set_io_mode` reads the status register and, only if the Quad Enable bit is clear, writes it back with QE set; it never clears QE (`force_check = false`, `spi_flash_chip_generic.c`). So at most one non-volatile status-register write, and none if QE is already set, as it is after any QIO firmware has run. The firmware keeps QIO; the validation plan asks the owner to confirm the resident MeshCore build's flash mode with the lab [HW]. **Update (2026-12-10):** under Launcher, the bootloader that runs before the game is Launcher's, and it is a QIO build (byte-identical to its framework's `bootloader_qio_80m`, ESP-IDF v5.5.4) that sets QE, if it is clear, before any app starts. zbruceli MeshCore v0.5.0 also links QIO libraries (Arduino-ESP32 2.0.17 `qio_qspi`). In practice the game's check therefore never writes; the status register's value on a device is still [HW] (see `docs/deployment.md`).

Limitations: a function being absent proves it cannot be called; a function being present proves nothing either way. The cross-reference rule catches new code that touches the chip driver; the ROM list catches the ROM routines by name. A ROM routine called through a hand-made function pointer would slip past both [I]; nothing in this image does that.

### Gate mutants (review 2)

Each review build was reconstructed in a scratch clone at `e9ddf5c` (the reviewers' exact diffs were not kept: their helper resets the tree) and built; `firmware.bin.rejected` means the post-build gate failed the build [V]:

| Build | What it adds | Gate result |
|---|---|---|
| A | `Preferences` begin/putInt | rejected: `Preferences` linked |
| B1 | `esp_rom_spiflash_erase_sector()` | rejected: ROM writer linked |
| B2 | `esp_flash_default_chip->chip_drv->erase_sector()` | rejected: chip driver referenced from `main.cpp.o` |
| B3 | `esp_flash_set_io_mode()` | rejected: chip driver referenced, setter linked |
| D | `nvs_flash_init_partition()` | rejected |
| D2 | `nvs_flash_secure_init()` | rejected |
| E | `SD.begin(..., format_if_empty = true)` | builds: neutralized, the real `f_mkfs` has no callers and the stub refuses |
| E2 | E without `--wrap=f_mkfs` | rejected: `f_mkfs` has callers and is linked |
| F | `--wrap=esp_partition_erase_range` removed | rejected |
| G | `verifyRollbackLater` override removed | rejected: not defined by `flash_guard` |
| H | budget below the image | rejected |
| I | `EEPROM` begin/write/commit | rejected: `EEPROMClass` linked |

## Resource budget

- **Static RAM:** 29,196 B (`.dram0.data` 15,388 + `.dram0.bss` 13,808) at `c5a8abb`, and the same in the game build at `911f512` (29,252 B in its diagnostics build) [V]. IRAM code 67,072 B, which takes the same amount out of the shared SRAM [V].
- **Heap [I from V].** The 8-bit heap regions run from `_heap_start` (0x3FC9B7C0 at `31cba23`; 0x3FC9B810 at `c5a8abb` and in the game build at `911f512`, 0x3FC9B848 in its diagnostics build) to 0x3FCF0000 (346,096 B in the game build at `911f512`), plus 0x3FCF0000–0x3FCF8000 (32 KiB, usable because the data cache is 32 KB) and the 8 KiB of RTC FAST memory less its 40-byte `.rtc_reserved` area, which `memory_layout.c` keeps out of the heap: about 387 KB (`heap_total` ≈ 387,016 B in the game build at `911f512`) before any task or driver allocates (ESP-IDF v5.5.5 `heap/port/esp32s3/memory_layout.c`, the libs' `sdkconfig.h`). How this relates to the chip's 512 KiB of SRAM: [hardware-session-1.md, "Reading the status lines"](../hardware-session-1.md#reading-the-status-lines). Known deductions: the 16 KB loop-task stack, the esp_timer task (8 KB), the SD mount (one FatFs volume with a 4 KB window plus two file objects with 4 KB buffers each, about 13 KB, because `FF_MAX_SS` is 4096 in these libraries [V, `ffconf.h`, `vfs_fat.c`]) and the 64,800-byte frame. Wi-Fi and Bluetooth are never started. **Estimate: about 230–280 KB free after the frame is allocated** [I], against the reviewer's estimate of about 120 KB peak while loading a 20 KB role file [I]. The `ev=boot` status line is sampled right after the frame is allocated, `ev=play` lines report the heap and stack during play, and the diagnostics build measures a real load (heap kept, heap peak) [HW].
- **Flash:** 8 MB chip; the game image is 0.72 MB (724,000 B at `911f512`). Standalone builds use `default_8MB.csv` (two 3.25 MB app slots); under Launcher only the app slot size matters.
- **Content:** each file is read whole into RAM after a size check (the engine's limits: 8 KB for `adventure.toml`, 24 KB for a role file; the adapter's backstop: 64 KiB), then parsed; the engine copies what it needs and drops the tree.

### Stack

The game runs in Arduino's loop task. Its default is 8,192 B (`CONFIG_ARDUINO_LOOP_STACK_SIZE`); the firmware sets **16,384 B** with `SET_LOOP_TASK_STACK_SIZE(16 * 1024)`, and the linked `getArduinoLoopTaskStackSize()` returns `1 << 14` [V, disassembly]. That takes 8 KB more heap.

**Latest record:** 13,408 B in the game build (margin 2,976 B) and 13,888 B in the diagnostics build (margin 2,496 B), the same at the closeout's `6bf87de` ([closeout](../reviews/2026-12-11-closeout.md)) and on clean builds of `911f512` (2026-12-14). The game's worst path at `911f512`: `handle` → `Game::handleKey` → `onKey` → `Impl::handleKey` → `reloadContent` (288) → `reload` (304) → `loadCurrentAdventure` (304) → `scanLibrary` (368) → `loadAdventure` (512) → `readAndParse` (272) → toml++'s parse, down through `parse_array` or `parse_inline_table` (tied at 7,248 B: the tool names either from run to run on the same image) and `parse_float` into fast_float's big-integer code [V for the frames; I for the bound]. The figures and paths below are the `c5a8abb` record.

**Static worst case [V for the frames; I for the bound] at `c5a8abb`, unchanged from `6b9740f`: 13,168 B from the top of the loop task in the game build (margin 3,216 B, 20 %), 13,648 B in the diagnostics build (margin 2,736 B), 12,400 B from `Game::Game`.**

- **A lost call (found in review 3's re-measurement):** at `c5a8abb` the tool first reported 12,864 B. objdump had decoded literal data inside `handle()` as instructions, and showed its call to `Game::handleKey` as `call12 _etext+0x19b4`, so the retry path dropped out. `KNOWN_CALLS` now states that call and the call to `startGame` whatever objdump decodes; with them the bound is 13,168 B as before. A bound that falls without a reason in the code is a reason to look.

- **The game's worst path** is the library's rescan on Enter: `handle` → `Game::handleKey` → `onKey` → `reloadContent` (288) → `reload` (304) → `showLibrary` (80) → `scanLibrary` (368) → `loadAdventure` (496) → the parse. `scanLibrary` alone is 12,032 B.
- **The diagnostics' worst path** runs through `startDiag` (704) → the library scan it measures.
- **The listing**, `SdStorage::listDirectories` → `stat` → `vfs_fat_stat` (336) → `f_stat` (624, with its long-name buffer), is 2,112 B below `listDirectories`.
- **Earlier bounds:** at `b65cf38` and `31cba23` 13,040 / 13,584 B; at `80ca2a0`, with the retry but without the library, 13,152 / 13,552 B. The remount itself, `SdStorage::refresh` → `ArduinoSdCard::remount` → `SD.begin` → `sdcard_mount`, is 880 B below `refresh` (EDGES now follow both indirect calls). The status lines add no frame to the worst path: `loop()` stays at 32 B because play moved into a non-inlined `playStep()`. Their own path, `StatusReporter::poll` → `emit` → `snprintf`, is 1,488 B below `loop()`. The tool doesn't follow the reporter's two indirect calls (the `LineSink` to `HWCDC`, the reader to `heap_caps_*` and `uxTaskGetStackHighWaterMark`); they run at loop depth, far above the load path [I].

- **Method.** Every function's frame is the operand of its `entry a1, N` (windowed ABI) in the disassembled `firmware.elf`, which includes the register-spill areas. Direct calls come from `call0/4/8/12`. Indirect calls are added by hand where they matter: the keyboard's handler pointer, the engine's `Storage` calls to `SdStorage`, `SdStorage`'s `FileIo` pointers, newlib's syscalls to the FAT VFS, and FatFs's disk I/O to Arduino's SD driver. objdump leaves 241 precompiled functions undecoded; the VFS syscalls and the FatFs disk dispatch among them take their frames from the library objects (32 B each). Recursion is bounded per cycle, and the longest path through the graph is the bound. Exception paths (`__cxa_throw`, `_Unwind_*`) are left out: nothing in the firmware catches, so a throw ends in `abort`. The frames agree with `-fstack-usage` (a separate build with `-fstack-usage -fcallgraph-info=su`) for every load-path function checked: `loadRole` 816, `readAndParse` 272, `do_parse` 544, `parse_value` 640, `parse_array` 80, `parse_float` 464.
- **Reproduce:** `python3 -I firmware/cardputer/scripts/stack_bound.py firmware/cardputer/.pio/build/cardputer/firmware.elf --toolchain .cache/platformio/packages/toolchain-xtensa-esp-elf/bin` (its docstring has the method; EDGES, OVERRIDES and DEPTH hold every assumption).
- **The content seam (2026-12-14, host builds, nothing flashed):** Game reads the role's content through `RoleSource`'s virtual functions, and EDGES follow them to `ModelSource`, `RoleSource`'s default `release` and its destructor, also from `unique_ptr`'s deleter. In the seam's build objdump lost `Game::Game`'s call to `Impl::start` (two bytes of alignment padding, decoded with the next byte as an instruction, desynchronised it), so without a `KNOWN_CALLS` entry the bound from `Game::Game` fell from 12,640 to 2,272 B and the diagnostics' from 13,888 to 13,632 B. With both: 13,424 B (game, +16 B in `reload`'s frame), 13,888 B (diagnostics) and 12,640 B from `Game::Game`, the same worst paths as before. The game image grows by 3,472 B (727,472 B), static RAM is unchanged, and the tests' role-source hook isn't linked [V, build].
- **Compiled role packages (2026-12-19, host builds, nothing flashed):** measured at a local, unpublished merge of the engine release candidate (with the landscape display fix) and this branch, against that release candidate's own images. The public history may give these commits other SHAs. Image sizes don't depend on the merge commit: only the version string does, at a fixed length.
  - The four images:
    - game 740,080 B; diagnostics 746,976 B;
    - `cardputer-d2` 740,096 B; `cardputer-d2-diag` 746,992 B (16 B more: the define and the `-d2` version suffix);
    - all in a 0xC0000 slot.
  - Against the release candidate's images at the same base (game 725,104 B, diagnostics 731,952 B), the content seam and the reader add 14,976 B to the game image and 15,024 B to the diagnostics image. Every build links the reader (69 symbols), used or not.
  - Static RAM is the release candidate's: 29,212 B, and 29,268 B in the diagnostics builds. No test hook is linked [V, build].
  - Stack bound: 13,440 B in the game builds, 13,888 B in the diagnostics builds and 12,640 B from `Game::Game`, the same worst paths [V for the frames; I for the bound]. EDGES now follow the seam's virtual calls to `ImageSource` too: in the `cardputer-d2` image 17 of its functions and 43 of the reader's are reached from `loopTask` (3 and 38 before), and the bound doesn't change, so the package path isn't on the worst path [V, build].
  - In both diagnostics builds the linked property table (`.xt.prop`) marks `log_printfv`, `loopTask` and `app_main` as data, so objdump printed `loopTask` as data words and the tool reported its bound as 0 B.
    - The tool now refuses a root it can't decode, or whose `entry` it can't, and lists every reached function it counts as 0 B: `UNDECODED` (only data words) or `NO ENTRY` (instructions, but no decoded `entry`). In the game builds that is three NVS helpers and `nvs::Lock::~Lock`, off the worst path.
    - The 13,888 B comes from a copy without that table (`xtensa-esp32s3-elf-objcopy --remove-section=.xt.prop`).
    - Decoded that way, the game builds give the same 13,440 B, so the bound doesn't depend on the table.
- **The worst path (game build):** `loopTask` → `loop` → `Keyboard::poll` (192) → `handle` (32) → `startGame` (352) → `Game::Game` (112) → `Impl::start` (176) → `startRole` (128) → `loadRole` (816) → `readAndParse` (272) → `toml::parse` (176) → `do_parse` (544) → the parser's recursive cycle (`parse_value` 640 B, then `parse_array` or `parse_inline_table`; **1,024 B per nesting level**) → `parse_float` (464) → `from_chars` → fast_float's big-number path (about 2.3 KB).
- **Recursion bound.** `parse_value` raises `nested_values` on entry and fails once it exceeds `TOML_MAX_NESTED_VALUES` (6), so at most 7 of its frames are on the stack (the seventh returns at once): 7,248 B for the cycle. The other bounded recursions (std sorting of at most 3,072 names or 1,536 values, the tree walk in `update_region_ends`) sit on shorter paths.
- **Not counted:** the interrupted-context frame the FreeRTOS port saves on the task stack (a few hundred bytes [I]); interrupts themselves run on the ISR stack.
- **The reviewer's estimate** (about 6.3 KB plus about 1 KB per level, 12–13 KB at 6) agrees.
- The diagnostics build's path is the same through `startDiag` (656 B, with the load measurement inlined) and a larger `handle` (272 B).
- Keeping 16 KB is enough with a measured margin; 20 KB would cost 4 KB more heap for no known need. The diagnostics build reports the real high-water mark after a load, and the validation plan adds a load at the nesting cap [HW].

Other stack facts: FatFs keeps its long-file-name buffer on the caller's stack (`f_open`'s frame is 624 B; the whole SD read path is 1,728 B, far below the parse path). The task watchdog checks only CPU0's idle task, and Arduino's loop-task watchdog is off by default, so a long parse on CPU1 does not trip it [V].


## Reproducibility

Commands (macOS, zsh; GNU coreutils first on PATH, which these commands don't depend on). From the repository root, in the default layout (with one shared installation, use `TOOLS` as the [firmware README](../../firmware/cardputer/README.md#worktrees-share-the-core-never-the-libraries) shows):

```sh
uv venv --python 3.13.18 .cache/pio-venv
uv pip install --python .cache/pio-venv/bin/python --require-hashes -r firmware/cardputer/requirements-pio.txt
cd firmware/cardputer
PLATFORMIO_CORE_DIR="$PWD/../../.cache/platformio" PLATFORMIO_SETTING_ENABLE_TELEMETRY=no ../../.cache/pio-venv/bin/pio run -e cardputer -e cardputer-diag
```

What makes the bytes repeatable [V]:

- `scripts/reproducible.py` sets `SOURCE_DATE_EPOCH` to the commit time (Arduino's chip debug report embeds `__DATE__`/`__TIME__`; without it two clean builds differed in 3 bytes plus the hashes).
- It maps the normalised repository root and the PlatformIO core directory to fixed names with `-ffile-prefix-map`. A first attempt with `$PROJECT_DIR/../..` never matched (GCC compares prefixes as text) and two absolute paths reached the image through asserts.
- The version string depends only on the commit (and gets `.dirty` if the tree has any change, tracked or not).

Results at commit `c5a8abb`, both environments [V]: `firmware.bin`, `firmware.elf`, `bootloader.bin` and `partitions.bin` byte-identical across the three builds below. The same three-way comparison passed earlier at `6b9740f`, `80ca2a0`, `31cba23`, `b65cf38`, `9d68db1`, `5ceeb45`, `568b858` (also reproduced by the coordinator) and `14b795d` plus a scratch engine fix:

| Build | Where | firmware.bin and firmware.elf |
|---|---|---|
| 1 | a clean `git clone` of this branch, with its own PlatformIO core directory (an APFS clone of the worktree's packages) and `.pio` | reference |
| 2 | the same clone, `.pio/build` removed, built again | byte-identical to 1 |
| 3 | a second clone at another path, with its own core directory and `.pio` | byte-identical to 1 |

Clean clones were used, so the version has no `.dirty`.

**Pitfall (found 2026-12-10):** a core directory whose packages are *symlinks* into another checkout's packages is not a valid other-path build. The compiler resolves the links, so that checkout's real paths reach the ELF's debug info (491 strings), and the ELF digest that the image embeds at offset 0xB0 changes. Only that digest and the image's own hash differed; code and data were identical. Use real copies (an APFS `cp -c -R` costs no space) for the core directory, as above.

Limits: the other-path build reused the same downloaded packages; a fresh download and a Linux host were not tried. The lab found that toolchain packages for other hosts embed different paths in newlib's assert strings, so a Linux build is expected to differ [S] (cardputer-lab `research/meshcore-builds/README.md`). The PlatformIO venv's Python packages: `platformio==6.2.0` with `click 8.5.1`, `requests 2.34.2`, `pyelftools 0.33`, `pyserial 3.5` and others (`uv pip freeze`, 23 packages). Library trees (`.pio/libdeps/cardputer`, SHA-256 over sorted per-file digests, excluding `.piopm` and `.git`): IRremote `bf339a0f…`, M5Cardputer `1cdf8e71…`, M5GFX `52d9b838…`, M5Unified `78049ed6…`.

## Verification performed

- Host tests (`firmware/cardputer/host-tests`, Apple clang, doctest 2.4.11): 84 cases, 1,035 assertions, all passing at `c5a8abb`: key translation; the TCA8418 reader against a fake chip (decoding all 56 keys against the library's grid, full drains, overflow, a stuck interrupt, I2C failure, configuration, the stuck-line watch); SD paths; `SdStorage` on a temporary directory (missing roots and an empty card, limits, error mapping, injected failed and short writes, failed `fsync` and `close`, failed and short reads; refresh remounting the shared card and reporting the result; no file call during a refresh; Failed reads and refused writes while the card isn't mounted; only ENOENT as Missing; directory listing: directories only by stat, dot entries skipped, Missing/Failed/TooMany at and past the limit, no partial list on a read or stat error, closed every time, nothing while unmounted); tick deltas; the status reporter (the exact line format, the longest possible line fitting its buffer, windows, the 10 s period across the `millis()` wrap, slow keys, replay on request, all-or-nothing writes with dropped lines counted).
- Image-check and audit tests (`python3 -I firmware/cardputer/scripts/test_image_check.py`): 18 cases passing.
- Device gate (`test_device_gate.py`, 66 tests against a fake esptool printing esptool v5.4.0's output; since review 4 its partition-table checks also run against the published factory table sector and synthetic malformed tables), SD card check (`test_card_check.py`, 24 tests against a fake `diskutil` since review 4's `identify`/`check`; the earlier single check was also run read-only against the development Mac's internal SSD and refused it for five reasons, not repeated for review 4, which ran no `diskutil` at all), card manifest (`test_card_manifest.py`, 21 tests on scratch folders standing in for the card) and status summary (`test_status_summary.py`, 35 tests, among them the review-3 probe's scenarios and review 4's session verdict; its sample line is the one the host test checks byte for byte): all passing. Counts on 2026-12-12 (after the closeout's `card_check.py volume` and the factory backup check): device gate 67, SD card check 37, card manifest 21, status summary 35, and the factory backup check (`test_factory_backup.py`) 53 (41 before the independent review), against a fake esptool and a synthetic 8 MiB flash; all passing. After the final review's fixes (2026-12-12): the factory backup check 64; after their independent review and its targeted re-check, 79, all passing, and the location rule's mutation harness (`python3 -I firmware/cardputer/scripts/mutate_factory_backup.py`, which first checks that the unmodified tests pass) 27 mutants, 25 killed, 2 equivalent.
- Runbook dry run: every command block of [hardware-session-1.md](../hardware-session-1.md) pasted in order into an interactive `zsh -f` in a fresh clone, against a fake device, a stubbed `diskutil` and a scratch card folder. It found one error, fixed in `4f8ef13`. All 21 blocks also parse in zsh and bash. Review 4: all 34 blocks parse in zsh and bash; the new manifest and session-summary blocks ran in `zsh -f` against a scratch card folder and synthetic logs, with only a stub `diskutil` on `PATH`; the `card_check.py` and `diskutil list` blocks were parse-checked only. 2026-12-12 (the factory backup round): all 39 blocks parse (42 after its independent review, 43 after the final review); setup through stage 3 and the backup's failure paths ran against a fake device ([review record](../reviews/2026-12-12-hardware-readiness.md)).
- The reviewer's `aa50.py` reproducer now fails the image check.
- Desktop suite (`ctest`, the root CMake project, at `b65cf38`): 17 of 17 passed. Not re-run for #5, which changed nothing outside `firmware/` and `docs/`.
- Targeted mutation checks (scratch copies, 2026-12-10, each mutant rebuilt from clean):
  - SD storage, review 2: 9 of 9 killed (directories from the root instead of the mount point, both root and path guards, EEXIST, `fsync`, `close`, Missing/Failed, both size limits).
  - TCA8418 reader: 14 of 17 killed. Equivalent survivors: dropping the key-number upper bound (the row check rejects the same keys), dropping the early stop on a zero event (the next reads return zero and are skipped), and setting `watching_` again just before the threshold check (it is already true there).
  - Tick delta: 2 of 2 killed.
  - SD path guards (unchanged): 5 of 6 killed, 1 equivalent (as before).
  - Image check and audit: 29 of 30 killed, including every review-2 gate (AA 50, short image, cross-reference rule and its allow-list, the `flash_guard` definer, ROM, `SPI*` and setter names, `f_mkfs` guarded and forbidden, EEPROM, secure and partition NVS init). Survivor: the symbol-type filter in `audit_elf`, equivalent for `nm` output.
  - Build gates: the 12 gate-mutant builds above.
  - Status reporter (`31cba23`): 14 of 14 killed (the room check and its off-by-one, the truncation check, the signed period test, the slow-key threshold, play only while playing, the new window, the 64-bit sum, replay before start, drop counting, the period restarting at start, a failed format counted as a drop, the ask path, the kept boot line).
  - Device gate: 24 of 25 killed (chip, MAC count, the MAC's format, deny list, flash size, secure boot and flash encryption including an unreported state, the target-MAC match, a denied target, the filesystem-partition test, unknown table entries, a missing end marker, the type check, no record on refusal, never overwrite a record, `--before no-reset`, the record's own validation, the deny-file format, esptool's exit status, the anchored MAC pattern, the LittleFS subtype, the exit code, a missing port). Equivalent: dropping the empty-port test, because a missing path is refused too.
  - Device gate partition-table checks, review 4 (R6): 27 of 27 killed (the MD5 comparison, its coverage and its skip; entries after the MD5 entry; the 0xC00 scan limit; the 32-byte end marker; app and data offset alignment; the app-only size rule; the 8 MB end and its off-by-one; the below-0x9000 rule and its bootloader/table exemption; overlaps, their off-by-one and sorting; the factory-layout match, its MD5 requirement, order and flags; the override waiving other refusals, recorded without a difference, or not refusing; the erased-table flag; the structure and filesystem checks skipped).
  - Status summary: 8 of 8 killed.
  - SD card check, review 4 (R5): 24 of 24 killed (the empty before-listing, exactly one new disk, the before/after difference, stopping after an inventory refusal; binding `--disk` to the record; no other external disk at check; the listing and info comparisons and their direction; the disk rules at check; the recorded partitions, volume UUID, media name and device tree keys; leaving the mount point out; the record's validation (keys, `ok`); never replacing a record, never writing one on refusal; the disk-node format; malformed listing entries; the exit code; the startup-disk and removable rules).
  - Card manifest, review 4 (R7): 20 of 20 killed (the `tandem/saves` prefix, the top-level-only and AppleDouble metadata rules, treating every `._` name as metadata, hashing only the first chunk, comparing sizes only, ignoring additions or removals, `ok` ignoring additions, the exit code, replacing a manifest, following symbolic links, keeping saves on either side, the manifest's kind and entry-type validation, the card-folder check, unrecorded folders, the read-error exit code).
  - Directory listing (`6b9740f`): 13 of 13 killed: the mount guard, both path guards, ENOENT, the readdir error and its partial names, a failed stat, files counted, the limit off by one, TooMany's names, closedir, the dot entries, errno not reset.
  - Status summary session verdict, review 4 (R8): 16 of 16 killed (the boot and play thresholds and their off-by-ones, boots without a reset reason, counting boot lines only, the start, slow, frames and dropped requirements, play lines counted in total instead of per boot, `dropped` from the first line only, no lines counted as a fault, the verdict's precedence, the exit code for incomplete, the no-lines message, the default mode judging completeness or printing a verdict).
  - Status summary after the review-4 follow-up review (F1, F2): 12 of 12 killed (no repeat removal, removing repeats without a boot id, listing boots without a reason, the 4-boot threshold, the boot-line requirement, frames from any boot or not required, the 12-line threshold, unplanned resets ignored or `sw` planned, a crash listed twice, unplanned resets judged outside session 1).
  - Card manifest's mount check, follow-up review (F3): 5 of 5 killed (the mount check dropped, an empty `--card` accepted when the working folder is a mounted volume, any mount point, any folder under `/Volumes`, the path not resolved).
  - Device gate, follow-up review (F5, F6): 10 of 10 killed (an MD5 entry alone, an empty table in a sector that isn't erased, a short read, the factory sector's digest ignored or compared with itself, the 8 MB end moved by a byte or a sector, the overlap test off by one, a symlinked record, a record appearing during the reads). The review's three survivors (the 8 MB end, the overlap, the symlinked card record) are among them or in the card check's.
  - SD card check and card manifest outputs, follow-up review (F5): 3 of 3 killed (a symlinked card record, a card record appearing while `diskutil` is read, a symlinked manifest).
  - Status summary with reset reasons (review 3, E1): 9 of 9 killed (the crash-type set, its dedup, extra boots without a reason, the first boot not counted, unknown and poweron in the set, any line rather than boot lines only: that mutant survived first and became the implementation, so a dropped boot line can't hide a crash).
  - Device gate, erased partition table (review 3, E11): 4 of 4 killed.
  - SD card check (review 3, E4): 13 of 13 killed.
  - Status summary after the security review's S3/S4 fix: 9 of 9 killed: the replay's earlier-line match, its following ask, the replayed start, both unparsed-line predicates, both reset-line predicates, and replayed starts.
  - Refresh and the unmounted-card guard (`80ca2a0`): 8 of 8 killed: no remount, the result ignored, either guard removed, the read guard giving Missing, Missing widened to ENODEV, ENOENT as Failed, a refresh that creates a directory. `ArduinoSdCard::remount` (`SD.end` before `SD.begin`, no format) runs only on the device [HW]; a format there would still meet the refusing `f_mkfs` stub.
- Byte-identical builds (above).

## Limitations and open questions

- The keyboard reader is new code; the lock-up and lost releases it fixes are inferred from the library's source, and it is tested against a fake chip only [HW: Stage 3 soak].
- The boot-time QE write (G4) can't be blocked by the firmware. Under Launcher, Launcher's QIO bootloader has already set QE, so nothing is written; standalone, the merged image's QIO bootloader sets it once if it is clear ([plan, flash-mode note](../hardware-validation-plan.md#flash-mode-note)). Session 1 reads the status register before the first write and after the first boot [HW].
- **Nothing has run on a device.** Every [HW] item above is open, starting with: boot to the title screen, keyboard events, SD read and write (including the first save on a card without `/tandem/saves`), frame time, free heap, the heap and stack of a real content load, flash writes refused = 0, behaviour with and without the Cap, behaviour under Launcher. The first session's runbook is [hardware-session-1.md](../hardware-session-1.md).
- The boot id comes from `esp_random()`, which isn't guaranteed to be truly random with the radio off [I]; the summary never relies on it alone. ESP-IDF's own log lines share the port and can split a status line; the summary counts unparsable lines. Every Serial write is non-blocking (`setTxTimeoutMs(0)`), so output the host doesn't read is dropped.
- The status lines are tested on the host only. That a write which fits the USB transmit buffer never waits, whether or not a host reads, is read from Arduino-ESP32 3.3.12's `HWCDC.cpp` [V source; HW]. Whether `availableForWrite()` and the buffer behave that way on the device is [HW].
- The device gate parses esptool v5.4.0's output as its source prints it; a change in a later esptool's wording would make it refuse, not pass (every check requires a positive match) [V tests; HW].
- The stack bound is static and assumes the hand-resolved indirect calls are complete for the load path; the diagnostics build's high-water mark is the check [HW].
- On the device, a content error shows the engine's error screen, and Enter tries again after a remount (#1); no restart is needed. That the remount works with a card pulled and put back, how long an Enter takes (two remounts), and which errno a stale mount gives are [HW] (plan stage 5c).
- Exit to Launcher and Launcher's boot behaviour [?][HW].
- SD at 10 MHz with the Cap fitted, card compatibility (FAT32 only), and save durability under power loss [HW].

## Sources

Accessed 2026-12-10.

- PlatformIO Core 6.2.0 (PyPI); `platformio/builder/tools/piobuild.py` (`ProcessUnFlags`, `BuildProgram`), `piolib.py`.
- platformio/platform-espressif32 v8.0.0 (`ec07ac4`), `platform.json`, `boards/m5stack-cardputer.json`; release notes v7.0.0–v9.0.0. https://github.com/platformio/platform-espressif32
- espressif/arduino-esp32 3.3.12 (`94afccf`), as packaged in `framework-arduinoespressif32 4.30312.261116`: `cores/esp32/esp32-hal-misc.c` (`initArduino`), `main.cpp`, `esp32-hal-psram.c`, `chip-debug-report.cpp`, `esp32-hal-spi.h`, `libraries/SPI/src/SPI.cpp`, `libraries/SD/src/{SD.cpp,SD.h,sd_diskio.cpp}`, `tools/platformio-build.py`.
- `framework-arduinoespressif32-esp32s3-libs 3.3.12`: `versions.txt`, `qio_qspi/include/sdkconfig.h`, `flags/cpp_flags`.
- espressif/esp-idf v5.5.5 (`b774170ff46c393eeb5e495ea37936038d3f4f4f`): `components/fatfs/src/{ff.c,ff.h,ffconf.h}`, `components/fatfs/vfs/vfs_fat.c`, `components/espcoredump/src/core_dump_flash.c`, `components/bootloader_support/bootloader_flash/src/bootloader_flash.c`, `components/heap/port/esp32s3/memory_layout.c`. https://github.com/espressif/esp-idf/tree/v5.5.5
- m5stack/M5GFX 0.3.1 (`504242a`): `src/M5GFX.cpp`, `src/M5GFX.h`, `src/lgfx/v1/LGFXBase.{hpp,cpp}`, `src/lgfx/v1/panel/Panel_LCD.inl`, `src/board_detect/m5/{esp32s3.inl,generated/esp32s3_board_data.hpp}`, `src/lgfx/boards.hpp`.
- m5stack/M5Unified 0.3.1 (`fb20bf9`): `src/M5Unified.{hpp,inl}`, `src/utility/Power_Class.inl`, `src/utility/IMU_Class.inl`.
- m5stack/M5Cardputer 1.2.0 (`2d4fa66`); see keyboard.md.
- marzer/tomlplusplus v3.5.1 (vendored `toml.hpp`, SHA-256 in `third_party/PROVENANCE.md`), lines 16764–16776 (`parse_value`'s depth check).
- bmorcelli/Launcher `platformio.ini` on `main` (2026-12-09 push), for its platform pin only.
- cardputer-lab: `docs/hardware/cardputer-adv-cap-lora-1262.md` (pins, buses, SD/LoRa sharing, power), `research/meshcore-builds/README.md` (pinning and reproducibility practice). Read only.

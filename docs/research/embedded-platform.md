# Embedded platform: Cardputer ADV firmware build

How the game builds as standalone firmware for the M5Stack Cardputer ADV, what it costs in flash and RAM, how the SD card and FAT behave, and what keeps the firmware safe to run as a guest beside MeshCore under Launcher. Research and builds done 2026-12-10 on macOS (Apple silicon). The keyboard has its own document: [docs/keyboard.md](../keyboard.md).

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved.

## Status

| State | What |
|---|---|
| Implemented | `firmware/cardputer`: PlatformIO project running the real engine; adapter (display, keyboard, SD storage on the reviewed `Storage` contract, tick loop, error screens); flash guard; post-build image check and audit; a diagnostics build for hardware validation |
| Automatically validated | Builds of both environments (with a scratch rename of one engine helper, see [The real engine on the device](#the-real-engine-on-the-device)); host tests of key translation, SD path rules and the SD storage with fault injection (36 cases); unit tests of the image check (11 cases); targeted mutation checks of the path guards, the storage, the image check and the build gates; byte-identical builds (twice in one checkout, once from another checkout and core path); a static worst-case stack bound for the load path |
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
- **The engine library covers every engine source [V].** `engine/library.json` builds `src/` as a whole, so the firmware compiles the same 12 files as `TANDEM_ENGINE_SOURCES` in `engine/CMakeLists.txt` (framebuffer, game, text, loader, toml_impl, rules, walkthrough, font_6x10, save, layout, draw, keys; checked in the build directory). toml++'s implementation is in `toml_impl.cpp` only: `loader`, `game` and `walkthrough` define no parser symbols. The firmware defines no `TOML_*` macro, so nothing can mix configurations.

### The real engine on the device

**`main` at `6d97dfe` does not compile for the device [V].** All 13 errors are in `engine/src/loader.cpp`, the first of them:

```text
engine/src/loader.cpp:357:56: error: no match for 'operator+' (operand types are 'std::__cxx11::basic_string<char>' and 'std::__detail::_Quoted_string<const std::__cxx11::basic_string<char>&, char>')
```

(lines 357, 445, 452, 469, 486, 562, 609, 629, 740, 752, 836, 865, 869). Cause: `loader.cpp` defines `std::string quoted(std::string_view)`. On the device, `toml.hpp` includes `<chrono>`, which in libstdc++ 14's C++20 mode includes `<bits/chrono_io.h>` and through it `<iomanip>` (traced with `-H`). A call `quoted(x)` with a `std::string` argument then finds `std::quoted(const std::string&)` by argument-dependent lookup, an exact match that beats the engine's `string_view` overload. The desktop's C++20 check target uses Apple clang's libc++, whose `<chrono>` doesn't pull in `<iomanip>`, so it cannot catch this. The fix belongs to the engine: rename the helper (or qualify its calls). **Everything measured below used a scratch copy with the helper renamed `quotedText`** (a 29-line rename, patch SHA-256 `9c4216ce8415fc6f55050e3e3a3d7ccc50b25a621b80a4b42f05e3a2384ea1e9`); nothing of it is committed here.

History: `main` at `b9dd884` compiled cleanly (image 880,176 B with toml++'s defaults, 688,240 B with `TOML_FLOAT_CHARCONV=1` and `TOML_INT_CHARCONV=1`), which led to the engine's `<charconv>` setting in review round 1.

## Review round 1: what the adapter does

The contract changes of review round 1 (`docs/reviews/2026-12-10-round-1.md`, merged in `e4f85af`) are adopted on branch `fix/firmware-contract-1`.

| Change | Adapter |
|---|---|
| `Storage::read(path, maxBytes)` → `ReadResult{Ok, Missing, TooLarge, Failed}`, size checked before reading | `SdStorage::read` implements it: `fstat` first, refuses anything over the caller's limit or the adapter's 64 KiB ceiling; ENOENT is Missing, everything else Failed |
| `write()` true only once durable | checked `write`, `fsync` (`f_sync`) and `close` (`f_close`) |
| slot files `<adventure>/slot0/<role>.sav` and `slot1/` under the saves root | saves root is `/sd/tandem/saves`, so `/sd/tandem/saves/<id>/slot0/<role>.sav` |
| `bool Game::resetProgress()` | not called by the adapter: the engine's Escape menu offers Restart and Choose another role |
| bare `` ` `` is Escape outside text entry; `;` `.` `,` `/` move and page | the adapter passes them as typed characters and Fn + `` ` `` as Escape (host-tested) |
| content loading recurses once per nesting level, capped at 6 | loop task 16 KB; static worst case in [Stack](#stack) |
| content limits: `adventure.toml` 8 KB, role files 24 KB, plus count budgets | enforced by the engine through `maxBytes`; the boot report prints free heap after the frame, and the diagnostics build measures a real load [HW] |
| toml++ v3.5.1 with `<charconv>` for numbers | sizes below; the stringstream/locale path is gone (about 3 KB of stream code remains) |
| present at most about 30 fps | the loop renders and pushes at most every 33 ms |

## Sizes

Commit `14b795d` plus the scratch engine fix above, version `0.1.0+g14b795d.dirty` (`.dirty` because of that fix). "Image" is `firmware.bin`, what Launcher installs. "Slot" is the image rounded up to 64 KiB. "Static RAM" is `.dram0.data + .dram0.bss`. IRAM code is 67,072 B [V, measured].

| Environment | Image (B) | Slot | Static RAM (B) | `.flash.text` / `.flash.rodata` (B) |
|---|---|---|---|---|
| `cardputer` (the game, real engine) | 707,632 | 0xB0000 (704 KiB) | 28,436 | 458,764 / 141,376 |
| `cardputer-diag` | 712,800 | 0xB0000 (704 KiB) | 28,460 | 463,584 / 141,696 |

SHA-256 (`firmware.bin`, then `firmware.elf`):

- `cardputer`: `60a70aea9a9b49ca6840f826380b6ed7c425bfe0ce8f7b01d89fe5c2f3f7b35a`, `2175832bd40b772003279213e37f8cc594b7f5d259af41de1277795e2fadd308`
- `cardputer-diag`: `bf75193c5246f519e131cfcc41ac799c5f0d0dee678168baab5b13db7993578a`, `c98a729c824ce46cab2a9cde7cc94003ba8e4cd56fe9792a9ab53777434d01ce`

These belong to that exact tree; once the engine fix lands on `main`, the version string and so the digests change, and the sizes should not.

- **Slot budget:** both fit 0x200000 with 1.31 MiB to spare; the image check and the hazard audit pass with no failures [V].
- **The engine costs 93 KB of flash** in the link map: toml++'s implementation 48 KB, the loader 24 KB, the game 9 KB, saves 5 KB, the rest under 4 KB each [V].
- **toml++'s number parsing:** with `<charconv>` the stringstream/locale path (about 170 KB in the earlier probe builds) is gone; floating-point `from_chars` costs 21 KB, and about 3 KB of stream code remains linked [V].
- Earlier configurations, for the record: the adapter with the placeholder engine was 583,744 B (`568b858`); a toml++ v3.4.0 probe cost about 262 KB with the stringstream path and 70 KB with `TOML_FLOAT_CHARCONV=1`.

### Where the bytes go (`cardputer`)

M5GFX 121 KB (of which fonts 18 KB), the engine 93 KB, merged string constants from all objects 67 KB (the map lists them under `main.cpp.o`, the first object; the adapter's own code is about 2 KB), newlib 63 KB (printf/scanf family), M5Unified 50 KB, Arduino core 36 KB, libstdc++ 33 KB (of which `from_chars` 21 KB), FatFs 19 KB, core dump 15 KB, NVS 11 KB (linked, never initialised) [V, from the link map]. Possible later savings, none needed now: a smaller font set in M5GFX, no core dump (needs a custom ESP-IDF build).

## Display

- ST7789V2, 135 × 240 panel used in landscape (`setRotation(1)`), on **SPI3_HOST**, 3-wire, 40 MHz write, 16 MHz read; offsets 52/40, inverted, backlight on G38 [V] (M5GFX 0.3.1 `esp32s3_board_data.hpp`, `cardputer_adv`). The SD card uses SPI2, so display and SD never share a bus.
- **Byte order [V].** The engine's frame is host-order RGB565 (little-endian on the ESP32). M5GFX treats a `const uint16_t*` as already byte-swapped (`swap565_t`) unless `setSwapBytes(true)` (`LGFXBase.hpp`, `create_pc(const uint16_t*, bool swap)`). The adapter passes `const lgfx::rgb565_t*`, so M5GFX converts while it sends; no global state is involved.
- **Cost per full frame [I].** 64,800 bytes at 40 MHz is 12.96 ms of SPI time at least. With conversion, M5GFX streams through its own buffers instead of one DMA transfer (`Panel_LCD::writeImage`), so the CPU is busy for about the same time [I]. The engine redraws only when `needsRender()` says so (ADR-0002). If a measurement shows a need, the adapter can convert strips into a byte-swapped DMA buffer and overlap conversion with transfer [HW: measure first].
- **Rate:** the loop renders and pushes only when the engine asks (`needsRender()`), and at most every 33 ms (about 30 fps), because the typewriter can ask on nearly every tick.
- **Memory:** the frame (64,800 B) is allocated once at startup. The adapter checks the largest free block first and shows an error screen instead of aborting if it is too small.

## SD card

- **Pins [V]:** SCK G40, MISO G39, MOSI G14, CS G12, on Arduino's `SPI` object, which is SPI2 (FSPI) on the ESP32-S3 (`esp32-hal-spi.h`: `#define FSPI 0 // ... S3 - SPI 2 bus`). `SPIClass::begin()` does not attach CS as hardware CS; the SD driver drives G12 itself [V] (`SPI.cpp`, `sd_diskio.cpp`). Matches the lab's pin map and M5Unified's `_pin_table_sd` [V].
- **Shared with the Cap LoRa-1262's SX1262 [V lab reference]:** SCK/MOSI/MISO shared, radio NSS on G5. `setup()` drives **G5 high before `SPI.begin()` and any SD access**, so the radio ignores the bus and leaves MISO to the card [I: usual SPI-slave behaviour, not checked in the SX1262 datasheet]. The firmware never touches G3 (radio reset), G4 (DIO1), G6 (BUSY) or the Cap's I²C expander at 0x43 [V, code]. With the board fixed, M5Unified/M5GFX touch only the display pins (G33–G38), the internal I²C bus (G8/G9, keyboard at 0x34), G0, G10 (battery ADC), G21 (LED) and G46 on the ADV [V, source reading]; they never write 0x43 for this board. Speaker, microphone, IMU and RTC are disabled, so the ES8311 and BMI270 are not addressed [V, `M5Unified.inl`]. G5 high is harmless without a Cap [I].
- **Frequency:** 10 MHz rather than M5Stack's example 25 MHz: the Cap adds load to the shared lines and content files are a few KB [I]. [HW] confirm reliable reads and writes.
- **Mount [V]:** `SD.begin(12, SPI, 10 MHz, "/sd", 2, false)`. Two file slots, because each costs a 4 KB buffer at mount and the game never has more than one file open. The last argument is `format_if_empty`, which stays false, so an unreadable card is reported and never formatted (`SD.cpp`, `sd_diskio.cpp`: `f_mkfs` only if `format_if_empty`). No card-detect pin exists [V lab]; a missing or pulled card shows up as a failed mount or failed reads. FAT12/16/32 only: ESP-IDF's FatFs is built with `FF_FS_EXFAT 0` (`ffconf.h`), so an exFAT card (most SDXC cards out of the box) will not mount [V]. Long file names are on (`FF_USE_LFN 2`, 255 characters, buffer on the stack) [V].
- **Layout:** content in `/sd/tandem/adventures/<dir>/`; saves in `/sd/tandem/saves/<id>/slot0/<role>.sav` and `slot1/` (the engine writes `<id>/slot<n>/<role>.sav` relative to the saves root, where `<id>` is the adventure's `id`). The diagnostics build writes only under `/sd/tandem/saves/_diag/`, which no adventure id can name. `joinSdPath` refuses absolute paths, `..`, `.` and backslashes (FatFs treats `\` as a separator), so nothing outside `/sd/tandem` is read or written [V, host tests]. Reads check the size with `fstat` before reading and refuse anything over the caller's limit or the adapter's 64 KiB ceiling, so an oversized file never costs RAM [V, host tests].
- **Errors:** no card, or no `adventure.toml`, shows an error screen that waits for any key and retries. Neither path can reboot [V, code; HW confirm].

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
| 1 | App-only `.bin`: magic 0xE9, no partition table, ESP32-S3, 8 MB header, appended SHA-256, unsigned | `scripts/image_check.py` after every build: magic, chip id 9, flash-size code 3 (8 MB), first segment in DROM (an app, not a bootloader or merged image), app-descriptor magic, checksum, appended SHA-256 recomputed, nothing after it (no signature block) | **Build** [V] |
| 1 | No secure boot, flash encryption or anti-rollback | `CONFIG_SECURE_BOOT`, `CONFIG_SECURE_FLASH_ENC_ENABLED` and `CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK` are unset in the libs' `sdkconfig.h` | [V] |
| 1 | Merged image only for standalone test flashing | Not produced by the build. The command to make one is in `firmware/cardputer/README.md`, labelled never for Launcher | [V] |
| 1 | No PSRAM | The libs are built with PSRAM support, but `CONFIG_SPIRAM_BOOT_INIT` is unset: Arduino's `psramInit()` tries, logs "PSRAM init failed!" and continues | [V]; [HW] confirm boot |
| 2 | Slot (size rounded up to 64 KiB) ≤ 0x200000 | `custom_app_slot_budget`; the check fails the build above it and renames the image `firmware.bin.rejected` | **Build** [V, mutation] |
| 3 | No NVS writes or erases | `nvs_flash_init` is wrapped to a no-op, so Arduino's `initArduino()` never initialises or erases NVS (it erases the whole partition on `NO_FREE_PAGES`/`NEW_VERSION_FOUND`, `esp32-hal-misc.c`); M5GFX's NVS write is skipped by the fixed board; no Preferences, Wi-Fi or Bluetooth | **Build** [V] |
| 3 | No otadata or boot-partition changes | The libs set `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`, so `initArduino()` would mark a `PENDING_VERIFY` app valid (an otadata write). The firmware overrides Arduino's weak `verifyRollbackLater()` to skip that | [V]; runtime [HW] |
| 3 | No OTA, SPIFFS, LittleFS or FAT on flash; no raw flash or partition writes; don't erase the coredump | All seven ESP-IDF flash write/erase entry points (`esp_flash_write`, `_write_encrypted`, `_erase_region`, `_erase_chip`, `esp_partition_write`, `_write_raw`, `_erase_range`) are linked to stubs that refuse and count (`-Wl,--wrap`, `src/flash_guard.cpp`). The libs enable core dump to flash (`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH`), so a crash would erase and write a coredump partition; the stubs stop that too. The boot report prints how many writes were refused | **Build** [V]; runtime [HW] |
| 4 | Mount without formatting; only `/tandem`; error screen, never a reboot loop | see [SD card](#sd-card) | [V] code and tests; [HW] |
| 4 | G5 high before SD access; never G3, G4, G6; never I²C 0x43 | see [SD card](#sd-card); pins checked against the lab's hardware reference | [V] code, source reading; [HW] logic probe optional |
| 5 | Boot behaviour under Launcher | Per the coordinator's Launcher research [S]: Launcher's bootloader starts Launcher on power-on and deep-sleep wake; resets and crashes restart the game. The game does not change otadata, so it cannot change that. An "exit to Launcher" (a short timed deep sleep) is not implemented; propose it for the engine/adapter only after the boot behaviour is confirmed | [?][HW] |
| 5 | Bootloader compatibility | The image is built with ESP-IDF 5.5.5; Launcher's bootloader is whatever its installed version built. App image format compatibility is expected [S] | [HW] |
| 6 | Version `X.Y.Z+g<commit>` on screen and serial; USB serial console kept | `scripts/version.py` (`.dirty` if the tree has changes); shown on every adapter screen and in each boot-report line; `ARDUINO_USB_CDC_ON_BOOT=1`, `USB_MODE=1` (USB-Serial/JTAG), `Serial.begin(115200)` | [V] code; [HW] |

### Hazard symbol audit

Run on every build by `scripts/post_build.py`, results in `.pio/build/<env>/image-check.json`; by hand with `python3 -I scripts/image_check.py <bin> --map <map> --nm-output <nm.txt> --json`. Two checks:

1. **Link map (`-Wl,--cref`):** each wrapped function must have no callers left and its `__wrap_` stub must come from `flash_guard`. For the record, the callers the stubs intercept (from the mutation runs): core dump, NVS, OTA (`esp_ota_ops.c`), `esp_partition`, `bootloader_flash.c`, and Arduino's `Esp.cpp` (`ESP.flashWrite` and friends).
2. **Final ELF (`xtensa-esp32s3-elf-nm`):** none of the real flash write/erase functions, `nvs_flash_init`/`nvs_flash_erase*`, `esp_ota_begin/write/end/set_boot_partition`, `esp_core_dump_image_erase`, Wi-Fi or Bluetooth start-up, SPIFFS/LittleFS/wear-levelled FAT, `UpdateClass`, `Preferences`, or Matter (`esp_matter`, `chip::`) may be linked.

Result for both environments: no failures [V]. Still linked, reported and harmless: `esp_ota_mark_app_valid_cancel_rollback` and friends (Arduino's rollback check, skipped; its otadata write would hit the stubs), `nvs_set_u32` (M5GFX's skipped autodetect path; NVS is never initialised), `esp_rom_spiflash_write_enable` (a ROM address). The flash chip driver's own write functions (`spi_flash_chip_generic_write` and similar) remain in the image, reachable only through the driver table from the public API functions, which are gone [I from V].

Limitations: a function being absent proves it cannot be called; a function being present proves nothing either way. The guard covers ESP-IDF's public API, not code that would drive the flash chip driver or ROM routines directly; nothing in this image does so [I].

## Resource budget

- **Static RAM:** 28,436 B (`.dram0.data` 15,372 + `.dram0.bss` 13,064) [V]. IRAM code 67,072 B, which takes the same amount out of the shared SRAM [V].
- **Heap [I from V].** The 8-bit heap regions run from `_heap_start` (0x3FC9B518) to 0x3FCF0000 (about 347 KB), plus 0x3FCF0000–0x3FCF8000 (32 KB, usable because the data cache is 32 KB): about 380 KB before any task or driver allocates (ESP-IDF v5.5.5 `heap/port/esp32s3/memory_layout.c`, the libs' `sdkconfig.h`). Known deductions: the 16 KB loop-task stack, the esp_timer task (8 KB), the SD mount (one FatFs volume with a 4 KB window plus two file objects with 4 KB buffers each, about 13 KB, because `FF_MAX_SS` is 4096 in these libraries [V, `ffconf.h`, `vfs_fat.c`]) and the 64,800-byte frame. Wi-Fi and Bluetooth are never started. **Estimate: about 230–280 KB free after the frame is allocated** [I], against the reviewer's estimate of about 120 KB peak while loading a 20 KB role file [I]. The `boot:` line of the serial report is printed right after the frame is allocated; the diagnostics build measures a real load (heap kept, heap peak) [HW].
- **Flash:** 8 MB chip; the image is 0.71 MB. Standalone builds use `default_8MB.csv` (two 3.25 MB app slots); under Launcher only the app slot size matters.
- **Content:** each file is read whole into RAM after a size check (the engine's limits: 8 KB for `adventure.toml`, 24 KB for a role file; the adapter's backstop: 64 KiB), then parsed; the engine copies what it needs and drops the tree.

### Stack

The game runs in Arduino's loop task. Its default is 8,192 B (`CONFIG_ARDUINO_LOOP_STACK_SIZE`); the firmware sets **16,384 B** with `SET_LOOP_TASK_STACK_SIZE(16 * 1024)`, and the linked `getArduinoLoopTaskStackSize()` returns `1 << 14` [V, disassembly]. That takes 8 KB more heap.

**Static worst case [V for the frames; I for the bound]: 12,848 B from the top of the loop task, 12,400 B from `Game::Game`. Margin: 3,536 B (22 %) of 16 KB.**

- **Method.** Every function's frame is the operand of its `entry a1, N` (windowed ABI) in the disassembled `firmware.elf`, which includes the register-spill areas. Direct calls come from `call0/4/8/12`. Indirect calls are added by hand where they matter: the engine's `Storage` calls to `SdStorage`, `SdStorage`'s `FileIo` pointers, newlib's syscalls to the FAT VFS, and FatFs's disk I/O to Arduino's SD driver. objdump leaves 241 precompiled functions undecoded; the VFS syscalls and the FatFs disk dispatch among them take their frames from the library objects (32 B each). Recursion is bounded per cycle, and the longest path through the graph is the bound. Exception paths (`__cxa_throw`, `_Unwind_*`) are left out: nothing in the firmware catches, so a throw ends in `abort`. The frames agree with `-fstack-usage` (a separate build with `-fstack-usage -fcallgraph-info=su`) for every load-path function checked: `loadRole` 816, `readAndParse` 272, `do_parse` 544, `parse_value` 640, `parse_array` 80, `parse_float` 464.
- **Reproduce:** `python3 -I firmware/cardputer/scripts/stack_bound.py firmware/cardputer/.pio/build/cardputer/firmware.elf --toolchain .cache/platformio/packages/toolchain-xtensa-esp-elf/bin` (its docstring has the method; EDGES, OVERRIDES and DEPTH hold every assumption).
- **The worst path:** `loopTask` → `setup` → `startGame` (304) → `Game::Game` (112) → `Impl::start` (176) → `startRole` (128) → `loadRole` (816) → `readAndParse` (272) → `toml::parse` (176) → `do_parse` (544) → the parser's recursive cycle (`parse_value` 640 B, then `parse_array` or `parse_inline_table`; **1,024 B per nesting level**) → `parse_float` (464) → `from_chars` → fast_float's big-number path (about 2.3 KB).
- **Recursion bound.** `parse_value` raises `nested_values` on entry and fails once it exceeds `TOML_MAX_NESTED_VALUES` (6), so at most 7 of its frames are on the stack (the seventh returns at once): 7,248 B for the cycle. The other bounded recursions (std stable sort of at most 1,536 values, the tree walk in `update_region_ends`) sit on shorter paths.
- **Not counted:** the interrupted-context frame the FreeRTOS port saves on the task stack (a few hundred bytes [I]); interrupts themselves run on the ISR stack.
- **The reviewer's estimate** (about 6.3 KB plus about 1 KB per level, 12–13 KB at 6) agrees.
- Keeping 16 KB is enough with a measured margin; 20 KB would cost 4 KB more heap for no known need. The diagnostics build reports the real high-water mark after a load, and the validation plan adds a load at the nesting cap [HW].

Other stack facts: FatFs keeps its long-file-name buffer on the caller's stack (`f_open`'s frame is 624 B; the whole SD read path is 1,728 B, far below the parse path). The task watchdog checks only CPU0's idle task, and Arduino's loop-task watchdog is off by default, so a long parse on CPU1 does not trip it [V].


## Reproducibility

Commands (macOS, zsh; GNU coreutils first on PATH, which these commands don't depend on). From the repository root:

```sh
uv venv --python 3.13.18 .cache/pio-venv
uv pip install --python .cache/pio-venv/bin/python 'platformio==6.2.0'
cd firmware/cardputer
PLATFORMIO_CORE_DIR="$PWD/../../.cache/platformio" PLATFORMIO_SETTING_ENABLE_TELEMETRY=no ../../.cache/pio-venv/bin/pio run -e cardputer -e cardputer-diag
```

What makes the bytes repeatable [V]:

- `scripts/reproducible.py` sets `SOURCE_DATE_EPOCH` to the commit time (Arduino's chip debug report embeds `__DATE__`/`__TIME__`; without it two clean builds differed in 3 bytes plus the hashes).
- It maps the normalised repository root and the PlatformIO core directory to fixed names with `-ffile-prefix-map`. A first attempt with `$PROJECT_DIR/../..` never matched (GCC compares prefixes as text) and two absolute paths reached the image through asserts.
- The version string depends only on the commit (and gets `.dirty` if the tree has any change, tracked or not).

Results at commit `14b795d` plus the scratch engine fix (patch `9c4216ce…`), both environments [V]. The same three-way comparison passed earlier at `9d68db1`, `5ceeb45` and `568b858` (placeholder engine; `568b858` was also reproduced by the coordinator):

| Build | Where | firmware.bin and firmware.elf |
|---|---|---|
| 1 | a clean `git clone` of this branch, with its own PlatformIO core directory (an APFS clone of the worktree's packages) and `.pio` | reference |
| 2 | the same clone, `.pio/build` removed, built again | byte-identical to 1 |
| 3 | a second clone at another path, with its own core directory and `.pio` | byte-identical to 1 |

Clones were used so the worktree's engine stays untouched; both clones carry the same uncommitted engine fix, hence `.dirty`.

Limits: the other-path build reused the same downloaded packages; a fresh download and a Linux host were not tried. The lab found that toolchain packages for other hosts embed different paths in newlib's assert strings, so a Linux build is expected to differ [S] (cardputer-lab `research/meshcore-builds/README.md`). The PlatformIO venv's Python packages: `platformio==6.2.0` with `click 8.5.1`, `requests 2.34.2`, `pyelftools 0.33`, `pyserial 3.5` and others (`uv pip freeze`, 23 packages). Library trees (`.pio/libdeps/cardputer`, SHA-256 over sorted per-file digests, excluding `.piopm` and `.git`): IRremote `bf339a0f…`, M5Cardputer `1cdf8e71…`, M5GFX `52d9b838…`, M5Unified `78049ed6…`.

## Verification performed

- Host tests (`firmware/cardputer/host-tests`, Apple clang, doctest 2.4.11): 36 cases, 333 assertions, all passing, including that bare `` ` `` `;` `.` `,` `/` reach the engine as characters. They include `SdStorage` on a temporary directory with injected failed and short writes, failed `fsync` and `close`, failed and short reads, an unopenable file, read-only directories and paths outside the root.
- Image-check tests (`python3 -I firmware/cardputer/scripts/test_image_check.py`): 11 cases passing.
- Targeted mutation checks (scratch copies, 2026-12-10, re-run on `14b795d` with the same results; each mutant rebuilt from clean, because macOS `make` missed same-second edits in a first run):
  - SD path guards: 5 of 6 mutants killed (empty, absolute, backslash, `..`, `.`). Survivor: `start <= size` → `start < size` is equivalent (it only skips the empty component after a trailing slash, which is allowed anyway).
  - SD storage: 16 mutants, 13 killed: ignoring a failed `fsync`, a failed `close`, a failed `write` or a zero-length one (which would loop forever), writing only once, not tolerating an existing directory, both path guards, missing reported as failed and the reverse, the caller's limit, the adapter's ceiling, ignoring a failed `read`. Three equivalent survivors, each still failing closed one step later: ignoring a failed `open` for writing (the next `write` or `fsync` on fd -1 fails), ignoring a failed `mkdir` (`open` then fails), dropping the regular-file check (`read` on a directory fails). Two tests came out of this: a second save into an existing directory, and an unopenable file reported as Failed rather than Missing.
  - Image check and audit: 15 of 16 killed. Survivor: dropping the symbol-type filter in `audit_elf` is equivalent for `nm` output, whose undefined symbols have no address column and are skipped by the field count.
  - Build gates: removing `--wrap` for `esp_partition_write`, `esp_flash_erase_region` or `nvs_flash_init`, and lowering the budget below the image (0x80000 with the placeholder engine, 0xA0000 with the real one), each failed the build with the expected message and renamed the image `firmware.bin.rejected`.
- Byte-identical builds (above).

## Limitations and open questions

- **`main` does not build for the device** until the engine's `quoted` helper is renamed (see [The real engine on the device](#the-real-engine-on-the-device)). The desktop's C++20 check target can't see this class of problem, because libc++ and libstdc++ include different headers transitively; only a libstdc++ build (this one, or a GCC build on Linux) can.
- **Nothing has run on a device.** Every [HW] item above is open, starting with: boot to the title screen, keyboard events, SD read and write, frame time, free heap, the heap and stack of a real content load, flash writes refused = 0, behaviour with and without the Cap, behaviour under Launcher.
- The stack bound is static and assumes the hand-resolved indirect calls are complete for the load path; the diagnostics build's high-water mark is the check [HW].
- On the device, a content error shows the engine's error screen ("Fix the content files, then restart."): restarting means switching off and on, and under Launcher that returns to Launcher first. An adapter key to reload content on that screen would need the coordinator's decision.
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

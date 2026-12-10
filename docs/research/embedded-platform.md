# Embedded platform: Cardputer ADV firmware build

How the game builds as standalone firmware for the M5Stack Cardputer ADV, what it costs in flash and RAM, how the SD card and FAT behave, and what keeps the firmware safe to run as a guest beside MeshCore under Launcher. Research and builds done 2026-12-10 on macOS (Apple silicon). The keyboard has its own document: [docs/keyboard.md](../keyboard.md).

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved.

## Status

| State | What |
|---|---|
| Implemented | `firmware/cardputer`: PlatformIO project; adapter (display, keyboard, SD storage, tick loop, error screens); flash guard; post-build image check and audit; a diagnostics build for hardware validation; two toml++ measurement builds |
| Automatically validated | Builds of all four environments; host tests of key translation, SD path rules and the SD storage with fault injection (35 cases); unit tests of the image check (11 cases); targeted mutation checks of the path guards, the storage, the image check and the build gates; byte-identical builds (twice in one checkout, once from another checkout and core path); a scratch build against `main`'s real engine |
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
| toml++ | v3.4.0, vendored (`third_party/`), `TOML_EXCEPTIONS=0` | the engine's parser |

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
- **The engine compiles cleanly for the ESP32-S3** (`framebuffer.cpp` and the placeholder `game.cpp`) with `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror -fno-exceptions` under GCC 14.2 [V]. toml++ v3.4.0 compiles without warnings through `-isystem` in the probe builds [V]. This branch still carries the placeholder engine; the real one is below.

### The real engine on the device

`main` gained the engine core after this branch started. In a scratch clone of this branch at `5ceeb45`, `main`'s `engine/` and `third_party/` (`b9dd884`) were checked out and the `cardputer` environment built. Nothing from that was committed [V]:

- **It compiles for the ESP32-S3** with the engine's flags under GCC 14.2: no errors, no warnings.
- **Size, toml++ defaults:** image 880,176 B (slot 0xE0000), static RAM 32,668 B.
- **Size with `TOML_FLOAT_CHARCONV=1` and `TOML_INT_CHARCONV=1`** (planned for the engine): image 688,240 B (slot 0xB0000), static RAM 28,556 B. The engine library is then 84 KB of flash, including toml++'s implementation and the 6 × 10 font.
- The engine compiles toml++ once, with `TOML_HEADER_ONLY=0` (`engine/src/toml_config.hpp`). The probe environments here use header-only mode in their own file; they become redundant once the engine's loader runs on the device, and can then be removed.

## Review round 1: what the adapter does

The engine review (`docs/review-round-1`, `80d0f62`) changes the contract; the engine adopts it on its next branch.

| Change | Adapter |
|---|---|
| `Storage::read(path, maxBytes)` → `ReadResult{Ok, Missing, TooLarge, Failed}`, size checked before reading | `SdStorage::readLimited(path, maxBytes)` already returns those four outcomes and checks the size with `fstat` first; `read()` maps onto it today. Adopting the new interface is a rename |
| `write()` true only once durable | already: checked `write`, `fsync` (`f_sync`) and `close` (`f_close`) |
| `bool Game::resetProgress()` | not called by the adapter |
| content loading needs about 6.3 KB of stack plus about 1 KB per nesting level | loop task raised to 16 KB (see [Resource budget](#resource-budget)) |
| content limits: `adventure.toml` 8 KB, role files 24 KB; peak heap about 120 KB for a 20 KB role file [I, reviewer] | the adapter's own ceiling stays 64 KiB per read as a backstop; the boot report prints free heap after the frame is allocated, so the limit can be checked [HW] |
| toml++ with `TOML_FLOAT_CHARCONV=1`, `TOML_INT_CHARCONV=1` | measured above: −192 KB of image with the real engine |
| present at most about 30 fps | the loop renders and pushes at most every 33 ms |
| in-game menu on Escape (restart role, choose another role) | Escape is Fn + `` ` `` on this keyboard; see the alias proposal in [keyboard.md](../keyboard.md#proposals-for-the-engines-binding-table-coordinators-decision) |

## Sizes

Commit `568b858`, version `0.1.0+g568b858`. "Image" is `firmware.bin`, what Launcher installs. "Slot" is the image rounded up to 64 KiB. "Static RAM" is `.dram0.data + .dram0.bss`. IRAM code is 67,072 B in every configuration [V, measured].

| Configuration | Image (B) | Slot | Static RAM (B) | `.flash.text` / `.flash.rodata` (B) |
|---|---|---|---|---|
| (a) adapter + placeholder `Game` (`cardputer`) | 583,744 | 0x90000 (576 KiB) | 28,100 | 365,772 / 111,292 |
| (a′) diagnostics build (`cardputer-diag`) | 586,976 | 0x90000 (576 KiB) | 28,124 | 368,524 / 111,724 |
| (b) (a) + toml++ parse of the adventure (`cardputer-tomlprobe`) | 846,016 | 0xD0000 (832 KiB) | 32,532 | 578,408 / 138,644 |
| (c) (b) with `TOML_FLOAT_CHARCONV=1` (`cardputer-tomlprobe-charconv`) | 653,616 | 0xA0000 (640 KiB) | 28,100 | 412,996 / 133,876 |
| real engine from `main` `b9dd884`, toml++ defaults (scratch, see above) | 880,176 | 0xE0000 (896 KiB) | 32,668 | |
| the same with `TOML_FLOAT_CHARCONV=1`, `TOML_INT_CHARCONV=1` | 688,240 | 0xB0000 (704 KiB) | 28,556 | |

SHA-256 at `568b858` (`firmware.bin`, then `firmware.elf`):

- (a) `a67aff74fdacf4a32e26d6296eea329c83a3ee28a1e3827e2bd66b54aa49487b`, `0ea3c39af1574c5f8b95c4ae05a552c5ad7868daf77780b44fdbb5fb7710a20a`
- (a′) `24e81c347189dbd6a201d8775e6be36adf8249d1227e15ba6fc7433582256a4a`, `af855c23ebb8a8ad0bb924de32672f554e14e3ec813df20bfa2a5141c9ba3cae`
- (b) `16848e7731a3b6859069cbab6bc166611b841103dc3023ebd82f8a7059ed572e`, `636fb8c18ac7e2d1a2bcfbf5ac9d9130757a80c84f5630cad77f2ee15e5b5eab`
- (c) `3407b07ac9bf951b951b04b6e05d9d39e80db851efdfc47193f19e07354b0352`, `378369f2548a11e48698d2193c86d4ec7438dfe23f5d2768c419418f8fb1343f`

Every commit has its own digests, because the version string is in the image.

- **toml++ costs about 262 KB of image by default, or 70 KB with `TOML_FLOAT_CHARCONV=1` [V]** (probe builds; the real engine shows the same 192 KB difference). toml++ v3.4.0 sets `TOML_FLOAT_CHARCONV 0` for every GCC ("not supported by any version of GCC ... as of 26/11/2020", `toml.hpp` line 1106) and then parses floats with `std::istringstream`, which links libstdc++'s locale machinery (`locale-inst.o`, `wlocale-inst.o` and friends: about 168 KB) and wide printf from newlib. GCC 14's libstdc++ has floating-point `from_chars` (`floating_from_chars.o`, 21 KB). Setting the macro is the engine's decision (it applies to the desktop build too, where Apple clang's libc++ support for floating `from_chars` must be checked [?]). Recommendation: set it for the firmware at least.
- **Probe heap use** (the parsed tree per file, free heap and low-water mark) is printed by the probe builds on screen and serial [HW].
- **Launcher guest:** every configuration fits the 0x200000 budget with at least 1.2 MiB to spare. Compare with the actual slot sizes in the lab's Launcher layout.

### Where the bytes go (configuration (a))

M5GFX 121 KB (of which fonts 18 KB), newlib 57 KB (printf/scanf family), merged string constants from all objects 50 KB (the map lists them under `main.cpp.o`, the first object; the adapter's own code is about 2 KB), M5Unified 50 KB, Arduino core 36 KB, FatFs 19 KB, core dump 15 KB, NVS 11 KB (linked, never initialised) [V, from the link map]. Possible later savings, none needed now: a smaller font set in M5GFX, no core dump (needs a custom ESP-IDF build).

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
- **Layout:** content in `/sd/tandem/adventures/<adventure>/`, saves under `/sd/tandem/saves/` (the engine writes `saves/<adventure>/<role>.N.sav` relative to `/sd/tandem`). `joinSdPath` refuses absolute paths, `..`, `.` and backslashes (FatFs treats `\` as a separator), so nothing outside `/sd/tandem` is read or written [V, host tests]. Reads check the size with `fstat` before reading and refuse anything over the caller's limit or the adapter's 64 KiB ceiling, so an oversized file never costs RAM [V, host tests].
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

**Amend it in two small ways:**

1. **Put the two slots in different directories**, for example `saves/<adventure>/a/<role>.sav` and `saves/<adventure>/b/<role>.sav`. Then their directory entries are in different sectors, and a torn directory-sector write while saving one slot cannot damage the other's entry [I]. The FAT sector stays shared, which is the residual risk.
2. **Record that a save is complete only after `fsync` succeeds**, and that the engine shows a save failure rather than assuming success (the adapter's `write()` already returns false on any failed step).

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

Result for all four environments: no failures [V]. Still linked, reported and harmless: `esp_ota_mark_app_valid_cancel_rollback` and friends (Arduino's rollback check, skipped; its otadata write would hit the stubs), `nvs_set_u32` (M5GFX's skipped autodetect path; NVS is never initialised), `esp_rom_spiflash_write_enable` (a ROM address). The flash chip driver's own write functions (`spi_flash_chip_generic_write` and similar) remain in the image, reachable only through the driver table from the public API functions, which are gone [I from V].

Limitations: a function being absent proves it cannot be called; a function being present proves nothing either way. The guard covers ESP-IDF's public API, not code that would drive the flash chip driver or ROM routines directly; nothing in this image does so [I].

## Resource budget

- **Static RAM:** 28,100 B (`.dram0.data` 15,356 + `.dram0.bss` 12,744) [V]. IRAM code 67,072 B, which takes the same amount out of the shared SRAM [V].
- **Heap [I from V].** The 8-bit heap regions run from `_heap_start` (about 0x3FC9B3C0) to 0x3FCF0000 (about 347 KB), plus 0x3FCF0000–0x3FCF8000 (32 KB, usable because the data cache is 32 KB): about 380 KB before any task or driver allocates (ESP-IDF v5.5.5 `heap/port/esp32s3/memory_layout.c`, the libs' `sdkconfig.h`). Known deductions: the 16 KB loop-task stack, the esp_timer task (8 KB), the SD mount (one FatFs volume with a 4 KB window plus two file objects with 4 KB buffers each, about 13 KB, because `FF_MAX_SS` is 4096 in these libraries [V, `ffconf.h`, `vfs_fat.c`]) and the 64,800-byte frame. Wi-Fi and Bluetooth are never started. **Estimate: about 230–280 KB free after the frame is allocated** [I], which leaves room for the reviewer's estimate of about 120 KB peak while loading a 20 KB role file [I]. The `boot:` line of the serial report is printed right after the frame is allocated; it is the number to check [HW].
- **Stacks [V].** The game runs in Arduino's loop task. Its default is 8,192 B (`CONFIG_ARDUINO_LOOP_STACK_SIZE`), too little for content loading: about 6.3 KB plus about 1 KB per TOML nesting level (engine review, xtensa GCC 14.2 `-fstack-usage`; nesting capped at 4). The firmware sets **16,384 B** with `SET_LOOP_TASK_STACK_SIZE(16 * 1024)`; the linked `getArduinoLoopTaskStackSize()` returns `1 << 14` [V, disassembly]. That takes 8 KB more heap. FatFs keeps its long-file-name buffer (about 512 B) on the caller's stack. The task watchdog checks only CPU0's idle task, and Arduino's loop-task watchdog is off by default, so a long parse on CPU1 does not trip it [V]. The diagnostics build shows the loop stack's high-water mark [HW].
- **Flash:** 8 MB chip; the image is 0.57–0.88 MB. Standalone builds use `default_8MB.csv` (two 3.25 MB app slots); under Launcher only the app slot size matters.
- **Content:** each file is read whole into RAM, after a size check (the engine's limits: 8 KB for `adventure.toml`, 24 KB for a role file; the adapter's backstop: 64 KiB), then parsed. toml++'s tree costs more than the text [HW: the probe prints it]. The architecture's rule stands: copy what is needed, drop the tree.

## Reproducibility

Commands (macOS, zsh; GNU coreutils first on PATH, which these commands don't depend on). From the repository root:

```sh
uv venv --python 3.13.18 .cache/pio-venv
uv pip install --python .cache/pio-venv/bin/python 'platformio==6.2.0'
cd firmware/cardputer
PLATFORMIO_CORE_DIR="$PWD/../../.cache/platformio" PLATFORMIO_SETTING_ENABLE_TELEMETRY=no ../../.cache/pio-venv/bin/pio run -e cardputer -e cardputer-diag -e cardputer-tomlprobe -e cardputer-tomlprobe-charconv
```

What makes the bytes repeatable [V]:

- `scripts/reproducible.py` sets `SOURCE_DATE_EPOCH` to the commit time (Arduino's chip debug report embeds `__DATE__`/`__TIME__`; without it two clean builds differed in 3 bytes plus the hashes).
- It maps the normalised repository root and the PlatformIO core directory to fixed names with `-ffile-prefix-map`. A first attempt with `$PROJECT_DIR/../..` never matched (GCC compares prefixes as text) and two absolute paths reached the image through asserts.
- The version string depends only on the commit (and gets `.dirty` if the tree has any change, tracked or not).

Results at commit `568b858`, all four environments [V]. The same three-way comparison also passed at `9d68db1` (three environments) and `5ceeb45` (four):

| Build | Where | firmware.bin and firmware.elf |
|---|---|---|
| 1 | a clean `git clone` of this branch, with its own PlatformIO core directory (an APFS clone of the worktree's packages) and `.pio` | reference |
| 2 | the same clone, `.pio/build` removed, built again | byte-identical to 1 |
| 3 | a second clone at another path, with its own core directory and `.pio` | byte-identical to 1 |

Clones were used because the worktree had uncommitted documentation at the time, which (correctly) marks its builds `.dirty`.

Limits: the other-path build reused the same downloaded packages; a fresh download and a Linux host were not tried. The lab found that toolchain packages for other hosts embed different paths in newlib's assert strings, so a Linux build is expected to differ [S] (cardputer-lab `research/meshcore-builds/README.md`). The PlatformIO venv's Python packages: `platformio==6.2.0` with `click 8.5.1`, `requests 2.34.2`, `pyelftools 0.33`, `pyserial 3.5` and others (`uv pip freeze`, 23 packages). Library trees (`.pio/libdeps/cardputer`, SHA-256 over sorted per-file digests, excluding `.piopm` and `.git`): IRremote `bf339a0f…`, M5Cardputer `1cdf8e71…`, M5GFX `52d9b838…`, M5Unified `78049ed6…`.

## Verification performed

- Host tests (`firmware/cardputer/host-tests`, Apple clang, doctest 2.4.11): 35 cases, 330 assertions, all passing. They include `SdStorage` on a temporary directory with injected failed and short writes, failed `fsync` and `close`, failed and short reads, an unopenable file, read-only directories and paths outside the root.
- Image-check tests (`python3 -I firmware/cardputer/scripts/test_image_check.py`): 11 cases passing.
- Targeted mutation checks (scratch copies, 2026-12-10; each mutant rebuilt from clean, because macOS `make` missed same-second edits in a first run):
  - SD path guards: 5 of 6 mutants killed (empty, absolute, backslash, `..`, `.`). Survivor: `start <= size` → `start < size` is equivalent (it only skips the empty component after a trailing slash, which is allowed anyway).
  - SD storage: 16 mutants, 13 killed: ignoring a failed `fsync`, a failed `close`, a failed `write` or a zero-length one (which would loop forever), writing only once, not tolerating an existing directory, both path guards, missing reported as failed and the reverse, the caller's limit, the adapter's ceiling, ignoring a failed `read`. Three equivalent survivors, each still failing closed one step later: ignoring a failed `open` for writing (the next `write` or `fsync` on fd -1 fails), ignoring a failed `mkdir` (`open` then fails), dropping the regular-file check (`read` on a directory fails). Two tests came out of this: a second save into an existing directory, and an unopenable file reported as Failed rather than Missing.
  - Image check and audit: 15 of 16 killed. Survivor: dropping the symbol-type filter in `audit_elf` is equivalent for `nm` output, whose undefined symbols have no address column and are skipped by the field count.
  - Build gates: removing `--wrap` for `esp_partition_write`, `esp_flash_erase_region` or `nvs_flash_init`, and lowering the budget to 0x80000, each failed the build with the expected message.
- Byte-identical builds (above).

## Limitations and open questions

- **Nothing has run on a device.** Every [HW] item above is open, starting with: boot to the title screen, keyboard events, SD read and write, frame time, free heap, toml++ tree size, flash writes refused = 0, behaviour with and without the Cap, behaviour under Launcher.
- This branch carries the placeholder engine. `main`'s engine compiled for the device in a scratch build only; nothing of it has run on a device. The probe's toml++ heap figures will come from a probe that walks the tree the way a loader would, not from the real loader.
- `TOML_FLOAT_CHARCONV=1`: worth 192 KB of flash on the device; desktop support must be checked before the engine adopts it [?].
- C++20 on the device vs C++17 on the desktop: if the engine ever compiles differently in the two modes, the device build is the one that shows it.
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
- marzer/tomlplusplus v3.4.0 (vendored `toml.hpp`, SHA-256 in `third_party/PROVENANCE.md`).
- bmorcelli/Launcher `platformio.ini` on `main` (2026-12-09 push), for its platform pin only.
- cardputer-lab: `docs/hardware/cardputer-adv-cap-lora-1262.md` (pins, buses, SD/LoRa sharing, power), `research/meshcore-builds/README.md` (pinning and reproducibility practice). Read only.

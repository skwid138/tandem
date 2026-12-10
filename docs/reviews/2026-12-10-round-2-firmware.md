# Review round 2: firmware (2026-12-10)

Two independent reviewers, one lens each, reviewed the frozen snapshot `3ac50f8` without seeing each other's findings:
- **embedded correctness:** display, keyboard, SD and radio sharing, timing, stack, heap, failure paths, and the hardware validation plan;
- **guest safety:** whether the firmware stays silent on flash and whether the build gates catch regressions.

Both rebuilt the firmware in scratch from a clone of the pinned toolchain. The safety reviewer also ran nine deliberately broken builds against the gates. Nothing ran on hardware.

The coordinator re-checked C1 in the source: `SdStorage::write` creates only the directories below its root, and nothing creates the root itself.

## Findings and disposition

| ID | Lens | Finding | Severity | Fix owner |
|---|---|---|---|---|
| C1 | correctness | Saves are never written on a card prepared as the plan says: `/sd/tandem/saves` is never created. The desktop's `HostStorage` creates its root, which hid this | important | firmware |
| C2 | correctness | Keyboard lock-up: the M5Cardputer 1.2.0 TCA8418 reader can lose an edge-triggered interrupt and stop forever. Taking one event per pass can overflow the chip's 10-event FIFO during blocking work, losing releases [I from V; HW] | important | firmware (own polling reader that drains the FIFO; soak test) |
| C3 | correctness | Tick delta underflows when a retry from the error screen succeeds | nit | firmware |
| C4 / G6 | both | The radio's NSS (G5) may pulse low at boot, because `pinMode` comes before the level is set [I][HW] | nit | firmware |
| C5 | correctness | Crash-loop exposure: panic reboot has no delay; the diag build loads content and writes the SD card on every boot | nit | firmware (reset-reason gate, documented recovery) |
| C6 | correctness | Plan gaps: card pulled mid-game, battery only, USB unplug, brownout, a key held at start under Launcher, diag stack figure, how to trigger a software reset | nit | firmware (plan) |
| G1 | safety | The symbol gate misses flash writers below the `esp_flash` API: ROM `esp_rom_spiflash_*` and driver-layer tables (a broken build passed) | important | firmware (forbidden names; cross-reference allow-list) |
| G2 | safety | Nothing gates SD formatting: `f_mkfs` is linked, and `SD.begin(..., true)` passed every check | important | firmware (`--wrap=f_mkfs`) |
| G3 | safety | The image check doesn't apply Launcher's own merged-image test (`AA 50` at 0x8000; size ≤ 0x8010) | important (low probability) | firmware |
| G4 | safety | At boot, `esp_flash_init_main` calls `set_io_mode`, which can write the non-volatile status register (QE bit) outside the wrap; the doc claimed otherwise [I][HW] | nit | firmware (doc; the resident's flash mode as an owner/[HW] check) |
| G5 | safety | The gate let NVS-init, EEPROM and rollback-override regressions through, although the runtime wraps still blocked the writes | nit | firmware (forbidden names, check where `verifyRollbackLater` is defined); coordinator (deployment.md wording) |

## Found sound

- **Runtime protection:** every call site of the seven guarded flash write and erase functions goes to a refusing `__wrap_` stub (`initArduino`'s NVS erase, `rewrite_ota_seq`, the core-dump writers). No eFuse write is linked. The bootloader flash commands only read.
- **Gates that already work:** deliberately broken builds with Preferences, a dropped `--wrap`, or a slot over budget each fail.
- **Display and SD:** they use separate SPI hosts, and G5 is high before any SD traffic. The fixed board ID skips M5GFX's NVS autodetect. Nothing touches the Cap's I/O expander at 0x43 (the keyboard talks only to its own TCA8418 at 0x34).
- **Robustness:** a failed mount cleans up; size is checked before allocation; `write`, `fsync` and `close` are all checked.
- **Timing and memory:** repeat timing and the frame cap are safe across `millis()` wrap. The stack bounds re-run match (game 12,848 B; diag 13,200 B of 16 KB).

## Outcome

Recorded after the fix round is merged and re-verified.

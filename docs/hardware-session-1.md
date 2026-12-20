# Hardware session 1: the game alone on a new Cardputer ADV

The runbook for the first hardware session ([#5](https://github.com/skwid138/tandem/issues/5)). One new, unprovisioned Cardputer ADV plays the game alone, with the merged image written at 0x0. It covers the target, the recovery path, factory-only data, wrong-device protection, then the stages in order, then what comes later. The general plan, with expectations for every stage, is [docs/hardware-validation-plan.md](hardware-validation-plan.md). This runbook is the exact procedure for session 1 and refers to the plan for details.

**Run once: session 1, 2026-12-18 and 19** (firmware `911f512`; results kept privately, findings in [#27](https://github.com/skwid138/tandem/issues/27), folded in here on 2026-12-20). Prepared 2026-12-10 from source, documentation and builds only. A [HW] item stays open until a device session checks it; the findings session 1 established are labelled [V: session 1]. Updated 2026-12-12: a verified factory backup is now a prerequisite to the first write, and every write checks it ([`factory_backup.py`](../firmware/cardputer/scripts/factory_backup.py)); the toolchain is named by `TOOLS`, so any checkout can run the session.

Labels: **[V]** verified against a cited primary source (or measured here) · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved.

## The target and its exception

- **Device:** one new Cardputer ADV (ESP32-S3FN8, 8 MB flash, no PSRAM). Never powered on, no MeshCore identity, no personal data.
- **The card** (owner decision, 2026-12-11) is one of these:
  - **The lab's former 16 GB card.** It is used only once cardputer-lab has migrated its contents to the new 32 GB card, verified them, and the owner has approved repurposing it. This session doesn't own that migration, and stage 4 erases the card. **Status (2026-12-12):** the lab's records show the migration verified and the 32 GB card in normal use (2026-12-11), and the owner has approved repurposing the 16 GB card. Stage 4's erase still needs its own approval, and nothing formats a card unattended. A verified, owner-approved one-time file-level migration is enough; completing cardputer-lab #87 is not a prerequisite.
  - **Any other suitable card,** if the migration is delayed.
- **A verified factory backup comes before the first write** (owner decision, 2026-12-12). Stage 1 reads the full 8 MiB and verifies it against the same device; stage 3 and every later write refuse unless that evidence is complete.
  - **History:** the owner waived a factory backup for this unprovisioned device (2026-12-10), then chose to take one anyway (2026-12-11), and finally made it a prerequisite (2026-12-12). The waiver never applied to a provisioned device, such as the lab's, whose backups follow cardputer-lab's procedure.
  - **What counts as the backup:** `factory-flash.bin`, exactly 8,388,608 bytes, and `factory-backup.json`, the record [`factory_backup.py verify`](../firmware/cardputer/scripts/factory_backup.py) creates only after esptool's `verify-flash` matched the image against the device the wrong-device gate confirmed as the target. The record binds the target record (its MAC and exact bytes) to the image (its length and SHA-256). Before every write, `factory_backup.py require` (the `backup_ok` step) checks that the record, the target record and the image still agree. Incomplete, failed, malformed, stale or mismatched evidence stops the write.
  - **What it holds:** the flash only. Not the eFuses (base MAC, chip and flash configuration, security settings, calibration), which live in the chip; not the flash chip's status register (the Quad Enable bit); not the SD card.
  - **It stays private,** in the session's evidence folder outside any Git checkout (see [Evidence](#how-to-run-the-command-blocks)), with a verified [second copy](#the-second-copy-of-the-evidence) on other private storage encouraged, never committed, attached or uploaded, and is never written to another device. Writing it back onto this device would be an **exact original-device restoration**: a separate operation that session 1 does not authorize and this runbook doesn't describe. Going back to M5Stack's **public factory demo** is a different thing: the [recovery path](#recovery-path).
- **Never restore another device's identity or device-specific flash data onto this device.** This session writes only images built from this repository or M5Stack's published factory images, never a flash image read from a device, this one included.
- **Power: the side switch stays off for the whole session, and USB powers the device.** That is how download mode is entered, so the chip runs on USB alone [V M5Stack docs].
  - **Owner-observed, 2026-12-11:** the owner's existing ADV runs normally this way, including lab MeshCore with the LoRa Cap fitted and two-way messages with the T114. That is evidence for that device and configuration only, not for this device or this firmware.
  - That the game boots the same way on the new device is [I][HW]. Stage 5 confirms the actual power state (switch position, screen, normal behaviour) and records it.
  - If the screen stays dark on USB alone, stop and report: don't switch on to work around it within this session.
  - Battery-only play is a later stage.
- **Physical setup** (owner decision, 2026-12-11):
  - Only one Cardputer is connected to the Mac at a time.
  - The lab device is disconnected for the whole session, its identity protected by being absent; its MAC is also on the deny list.
  - The new device runs with its LoRa Cap removed.
  - **Power fully off before a card goes in or comes out:** USB unplugged and the side switch off. This applies to cables too (the plan's precondition 4).
  - **No powered card insertion or removal in session 1.** Stage 6's former retry option is not part of it.
- **The Cap LoRa-1262 stays off (removed) for session 1.** M5Stack's Mesh Kit guide says to remove the Cap before flashing, without a reason [S: cardputer-lab hardware reference]. The game never uses the radio. The Cap stages come later (plan stage 6), with the antenna attached before power-on.

## Recovery path

| Fact | Evidence |
|---|---|
| ROM download mode: side switch **off**, hold **G0**, connect USB-C, release G0 once powered. The screen stays dark. USB powers the device even with the switch off | [V] M5Stack docs, [Cardputer-Adv](https://docs.m5stack.com/en/core/Cardputer-Adv) and its [factory-restore guide](https://docs.m5stack.com/en/guide/restore_factory/cardputer_adv), read 2026-12-10 |
| Strapping: GPIO0 low (G0 has a 10 kΩ pull-up) and GPIO46 low at reset select download boot | [V] cardputer-lab hardware reference (ESP32-S3 datasheet v2.2, ADV schematic v1.0) |
| The download-mode loader is in mask ROM. No flash write can remove it, and nothing here burns eFuses or enables secure boot or flash encryption, which could restrict it. The gate refuses a device with either enabled | [V] ESP32-S3 boot architecture; `device_gate.py` |
| The USB port is the chip's own USB-Serial/JTAG controller (`/dev/cu.usbmodem*` on macOS). The ROM brings it up in download mode whatever the flash holds | [V] [ESP-IDF USB-Serial/JTAG console guide](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/usb-serial-jtag-console.html) (v5.5) |
| If an application reconfigures the USB pins or disables the controller, the port disappears. Recovery is manual download mode (GPIO0 low and a reset) | [V] same guide. The game does neither: it uses that controller as its console (`ARDUINO_USB_MODE=1`, `ARDUINO_USB_CDC_ON_BOOT=1`) [V build flags] |
| esptool can also reset a running chip into download mode through that controller, while the running firmware keeps it enabled. This runbook never relies on it: every esptool call uses `--before no-reset` | [V] esptool v5.4.0 `loader.py`; [I] for this firmware |
| After a panic the libraries reboot at once (`CONFIG_ESP_SYSTEM_PANIC_REBOOT_DELAY_SECONDS 0`), so a crash loop makes the port come and go. Manual download mode still works, because the ROM decides before any application code runs | [V] libs' `sdkconfig.h`; [I] behaviour [HW] |
| The game cannot crash-loop through content: after a panic, watchdog or brownout reset it shows "The game restarted" and waits for a key before loading anything | [V] `src/main.cpp`; [HW] |

**Recover a device that won't boot, crash-loops or has no port:**

1. Quit any serial monitor (Ctrl+C in its window). Switch off, unplug USB. Take out the SD card (removes the content as a cause). List the ports, into a recovery folder of its own so stage 1's lists stay as they were:

   ```sh
   R="$EV/recovery-$(date -u +%Y%m%dT%H%M%SZ)"
   mkdir "$R" && ls /dev | grep cu.usbmodem > "$R/ports-before.txt"
   cat "$R/ports-before.txt"
   ```

2. Hold G0, connect USB-C (a data cable, directly, no hub), release G0. The screen stays dark.
3. Find the new port, and set `PORT` to it (replace `XXXX`); then check that nothing holds it ([before download mode](#before-every-download-mode-step)). No new port: try another cable or Mac port, and repeat.

   ```sh
   ls /dev | grep cu.usbmodem > "$R/ports-after.txt"
   diff "$R/ports-before.txt" "$R/ports-after.txt"
   PORT=/dev/cu.usbmodemXXXX
   ```
4. Run the gate's `check` (stage 3) to confirm it's this device, then write a known-good image with its own approval: this session's game image (`tandem-game-merged.bin`, stage 3's block), or M5Stack's public factory demo (below). Both blocks check the factory backup first (`backup_ok`), as every write does. Never write `factory-flash.bin`: that is the exact-device restoration session 1 doesn't authorize.
5. If the gate refuses or esptool can't connect, stop and report. Don't improvise writes.

An interrupted write is recoverable the same way: the ROM is unaffected. Don't boot the half-written image; enter download mode and write again. A retry is a new write and needs its own approval.

**Back to the public factory demo.** This puts back M5Stack's published firmware, not this unit's own flash: its NVS contents and, if it shipped with an unpublished build, that build stay only in the private backup. M5Stack publishes the ADV's factory demo as merged images written at 0x0 [V GitHub API, 2026-12-10]:

| Release | Asset | SHA-256 | Published |
|---|---|---|---|
| `m5stack/M5Cardputer-UserDemo` `ADV-V0.3` | `K132-Adv-Cardputer-Adv-UserDemo-V0.3_0x0.bin` (2,690,480 B) | `7bb1532427c875445b16186b6139afa371f67ddbdc83ae5bfe4a9089c7883b74` | 2025-11-17 |
| same, `ADV-V0.2` | `K132-Adv-Cardputer-Adv-UserDemo-V0.2_0x0.bin` (2,666,240 B) | `aef6b3f57d5ef801d424c6429d18f491ab9ef6ce091e4e9cd3a1157c3d5f0e57` | 2025-10-23 |

M5Burner offers the same firmware [S]. Whether this unit shipped with one of these versions is unknown [?].

To put `ADV-V0.3` back (**Approval:** a flash write; the download itself writes only the evidence folder):

1. Download it into the evidence folder and check it against the table:

   ```sh
   mkdir -p "$EV/factory"
   curl -fL --proto '=https' -o "$EV/factory/K132-Adv-Cardputer-Adv-UserDemo-V0.3_0x0.bin" https://github.com/m5stack/M5Cardputer-UserDemo/releases/download/ADV-V0.3/K132-Adv-Cardputer-Adv-UserDemo-V0.3_0x0.bin
   (cd "$EV/factory" && echo '7bb1532427c875445b16186b6139afa371f67ddbdc83ae5bfe4a9089c7883b74  K132-Adv-Cardputer-Adv-UserDemo-V0.3_0x0.bin' | shasum -a 256 -c)
   ```

   **Expect:** `K132-Adv-Cardputer-Adv-UserDemo-V0.3_0x0.bin: OK`. **Stop on** anything else: never write a file whose digest doesn't match.

2. Quit the monitor, enter download mode ([before download mode](#before-every-download-mode-step)), then write it behind the gate and the backup check, checking the digest again:

   ```sh
   W="$(mktemp "$EV/write-factory-$(date -u +%Y%m%dT%H%M%SZ)-XXXX")"
   python3 -I "$GATE" check --port "${PORT:?set PORT first}" --target "$EV/target.json" --deny-mac-file "$EV/deny-macs.txt" > "$EV/check-before-write-factory.json" && backup_ok && (cd "$EV/factory" && echo '7bb1532427c875445b16186b6139afa371f67ddbdc83ae5bfe4a9089c7883b74  K132-Adv-Cardputer-Adv-UserDemo-V0.3_0x0.bin' | shasum -a 256 -c) && "$ESPTOOL" --chip esp32s3 --port "${PORT:?set PORT first}" --before no-reset --after no-reset write-flash --flash-mode keep --flash-freq keep --flash-size keep 0x0 "$EV/factory/K132-Adv-Cardputer-Adv-UserDemo-V0.3_0x0.bin" > "$W" 2>&1
   echo "exit $?"
   tail -n 4 "$W"
   ```

   **Expect:** `exit 0` and `Hash of data verified.` Unplug USB; the factory demo starts on the next power-up. It won't open the radio or Wi-Fi unless one of its apps is started [V UserDemo `ADV-V0.3` source]; keep the Cap off.

## Factory-only data: what a full write makes irrecoverable

The merged image covers 0x0 up to the end of the game app (about 0x0C1000; 0x0C0C20 at `e3cae1a`). `esptool merge-bin` fills every gap with 0xFF [V esptool v5.4.0 `cmds.py` `merge_bin`], so writing it at 0x0 replaces everything in that range. Flash beyond it is left as it was.

| Data | Where | After the write | Matters? |
|---|---|---|---|
| Base MAC, chip revision, ADC calibration, flash and security configuration | eFuse (one-time programmable), not flash | **Untouched.** `write-flash` cannot reach eFuse, and nothing here runs `espefuse` | [V] ESP-IDF/esptool. **Never run any `espefuse` command.** Not in the factory backup: a flash read can't see eFuses |
| ROM bootloader (download mode) | mask ROM | Untouched | [V] |
| Factory bootloader | flash 0x0 | Replaced by the game's | Re-obtainable from M5Stack's published images, if the unit's version is published [?] |
| Factory partition table | flash 0x8000 | Replaced by Arduino's `default_8MB.csv` | The factory layout is known: `nvs` 0x9000/0x4000, `otadata` 0xD000/0x2000, `phy_init` 0xF000/0x1000, `factory` 0x10000/4 MB [V] UserDemo `ADV-V0.3` `partitions.csv`; cardputer-lab firmware catalog |
| NVS contents | flash 0x9000–0xCFFF (factory layout) | Erased (0xFF padding) | The demo's settings namespace `cardputer` [V source `settings.cc`] and M5GFX's board-autodetect result [I]. **PHY (RF) calibration data**: none on a never-powered unit. In any case ESP-IDF does a full calibration and stores the result when NVS has none, about 100 ms once [V ESP-IDF [RF calibration](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/RF_calibration.html)]. M5 factory-test records: none documented [?]. **Nothing the game or a later firmware needs** [I] |
| `phy_init` partition | flash 0xF000 | Erased | Not used by default (`CONFIG_ESP_PHY_INIT_DATA_IN_PARTITION` off: the PHY init data is built in) [V ESP-IDF docs; UserDemo `sdkconfig.defaults` doesn't set it] |
| Factory app | flash 0x10000, about 2.6 MB | The first ~0.7 MB overwritten; the rest orphaned (never booted, harmless) until a later write | Re-obtainable as above [?] |
| Flash status register: Quad Enable (QE) bit | inside the flash chip, non-volatile, invisible to flash reads | The game's QIO bootloader sets QE once if it is clear; nothing ever clears it | Harmless and normal for QIO firmware. Recorded before and after (stages 1, 3, 10 and 11) [HW]. Not in the factory backup. See the [plan's flash-mode note](hardware-validation-plan.md#flash-mode-note) |
| SD card | the card | Untouched by flashing | — |

**Conclusion [I]:** the only bytes that can't come back from public sources are this unit's exact factory NVS contents and, if its factory build isn't one of the published versions, that build. Neither holds anything the game, MeshCore or Launcher needs. The owner waived the backup for this device, then decided (2026-12-11) to take it anyway, and (2026-12-12) made a verified backup a prerequisite to the first write: stage 1's verified read keeps both, privately. Keeping them is not restoring them: writing the backup back is an exact-device restoration that needs its own approval, and even that would not change the eFuses or the status register, which the backup doesn't hold.

## Wrong-device protection

The owner's lab Cardputer, which holds a real MeshCore identity, may be on the same Mac. Layers against a write to it (layer 6 is of another kind: it ties every write to this device's verified backup, and says nothing about which device is on the port):

1. **Physical:** unplug the lab device from the Mac for the whole session. Its MAC goes on a deny list instead.
2. **Download mode only:** every esptool call in this runbook uses `--before no-reset --after no-reset`, so esptool never runs its reset sequence [V esptool v5.4.0 `loader.py`], and a device running firmware should not answer. Opening the port does reset a running chip through its USB-Serial/JTAG controller: with PlatformIO's monitor and `--dtr 0 --rts 0`, the game (`911f512`) restarted (`rst:0x15`, `reset=usb`) and didn't enter download mode [V: hardware session 1's serial logs, 2026-12-18 and 19; private]. So opening a port interrupts whatever a running device is doing. Whether esptool's own open does the same, and what a reset does to other firmware (MeshCore while it writes its flash, for one), is [?][HW]. Layer 1, unplugging every other device, stays the primary protection.
3. **Port:** the target's port is the one that appears when the new device is plugged in (stage 1).
4. **`identify`** ([`firmware/cardputer/scripts/device_gate.py`](../firmware/cardputer/scripts/device_gate.py), read-only): records the target only if it is an ESP32-S3 with exactly one MAC, 8 MB of flash, and secure boot and flash encryption off. Its MAC must be on no deny list. Its partition table at 0x8000 must be:
   - **well formed** by ESP-IDF's own rules: entries, then an end marker within 0xC00 bytes; an MD5 entry, if present, that matches the entries before it, with nothing after it; offsets aligned (app partitions to 64 KiB, the rest to 4 KiB), app sizes in 4 KiB steps; nothing below 0x9000, past 8 MB, or overlapping [V ESP-IDF v5.5.5 and v5.4.2 `gen_esp32part.py`, `flash_partitions.c`];
   - **free of filesystem partitions.** The lab's MeshCore identity lives in one (`mcdata`, SPIFFS);
   - **M5Stack's factory layout, exactly:** `nvs` 0x9000/0x4000, `otadata` 0xD000/0x2000, `phy_init` 0xF000/0x1000, `factory` 0x10000/4 MB, flags 0, with its MD5 entry, in a 4 KiB sector identical to the published one (SHA-256 `45243667…7e5f`, which also covers the bytes the bootloader never reads) [V UserDemo `partitions.csv` at `ADV-V0.2`, `ADV-V0.3` and `CardputerADV` `9d71903`; the published `ADV-V0.3` image's table sector]. Whether a unit leaves the factory with this layout is [I][HW]. Any other well-formed table without a filesystem partition is refused unless the owner reads it and accepts it with `--accept-unexpected-layout`, which the record keeps (`unexpected_layout_accepted`, `layout_differences`). That flag never waives the deny list, chip, flash size, security, filesystem-partition, erased-table or malformed-table refusals. Custom partition types and subtypes (0x40–0xFE) mean nothing ESP-IDF defines, so the gate can't judge them; a table that has one is not the factory layout, and reaches a record only through that flag.
   - **Erased** means the whole 4 KiB sector is FF. A sector with no partitions but other bytes (an MD5 entry alone, anything after an end marker) is malformed, not erased.

   The record is never overwritten. What `identify` can't establish: that a device with the factory layout is new (any unit still running the factory demo has it), or anything about the flash beyond the table.
5. **`check` before every write,** chained with `&&`: the same reads, and the MAC must equal the recorded target's. A refusal or an esptool failure stops the chain, so nothing is written.
6. **`backup_ok` before every write** (since 2026-12-12), in the same chain: [`factory_backup.py require`](../firmware/cardputer/scripts/factory_backup.py) reads only files. It refuses unless stage 1's backup record exists and is complete, names the target in `target.json` (its MAC and the record file's exact bytes), says `verify-flash` matched on that same device, and `factory-flash.bin` still has the recorded 8,388,608 bytes, SHA-256 and partition-table sector. It refuses first if any of the three files (`target.json`, the image, the record) depends on a Git work tree, wherever each is: if any folder its path passes through, with symbolic links resolved, is in one. That covers a link into a checkout (the evidence root, a parent folder, the file itself) and a path that runs through a checkout to files elsewhere. The partition-table comparison is not what binds the backup to the device (every new ADV has the same factory table): the MAC, `verify-flash` against that device, and the digests are. It ties every write to a verified backup of this device; it says nothing about the device on the port, which is `check`'s job. **What it can't tell:** a record `verify` made from one made by hand to agree. Nothing is signed: anyone who can write the evidence folder can make an image, a target record and a backup record that agree, without a device. The checks catch mistakes and failures (a failed read or verification, the wrong device, a missing, modified or replaced file, stale or mismatched records, evidence Git could delete), not deliberate fabrication. The operator and this Mac are trusted.

**Why not the lab's gates:** cardputer-lab's `rgate`, `fgate`, `pgate` and `egate` bind each write to a verified backup image and a recovery session of a provisioned device (`tools/recovery/recovery.sh`, `docs/guides/meshcore-identity-backup.md`). A new device has no lab recovery session to bind to. The part that applies is mirrored here without depending on the lab: `macrec` (exactly one MAC), `security_ok`, and the `gate && write` pattern. Additions: the partition-table test and `--before no-reset`. (Until 2026-12-12 this said "a new device with no backup has nothing to bind"; since then each write is bound to this device's own verified factory backup, layer 6, with Tandem's own small check rather than the lab's recovery tooling.)

**Limits:** checks run at fixed points. Each esptool call is its own connection, so a device swapped between `check` and the write is not excluded; physical separation covers that. The gate is tested against a fake esptool that prints esptool v5.4.0's output, and its table checks against the published factory table sector and synthetic tables (67 tests; mutation checks: review 3, 24 of 25 mutants killed, the other equivalent; review 4's table checks, see [docs/research/embedded-platform.md](research/embedded-platform.md#verification-performed)) [V], not against hardware [HW]. The backup check (`factory_backup.py`) is tested the same way, against a fake esptool and a synthetic 8 MiB flash, with the target record made by the real `identify` (79 tests: missing, truncated, resized, symlinked, modified and replaced images; a failed or silent `verify-flash`; an image changed during it; a wrong or deny-listed device; a port that doesn't exist; another esptool version; evidence inside a Git work tree, reached through a symbolic link into one (the evidence root, a parent folder, the file itself) or through one (directly or by way of links), by a relative path, or split with one file inside and the others outside, and a later session's folder inside one; `outside` on folders in, through and beside checkouts (a checkout itself, a link to one, one Git can't open, `..` after a link), and its refusal of relative and option-like arguments; a folder that can't be searched; an unwritable folder; missing, malformed, incomplete and failed records, records edited to name another image, a minimal hand-made record, records of another target, of another version or verified on another device; a replaced target record). One test pins the limit above: a consistent record made by hand for an image read from no device passes. Its mutation check (2026-12-12, after the independent review) killed 35 of 36 mutants; the other is equivalent (a record whose MAC is malformed can never equal the target's validated MAC, so the MAC comparison refuses it anyway). The reviewer's own 32 probe mutants found three untested predicates, now tested; the rest were equivalent [V] ([review record](reviews/2026-12-12-hardware-readiness.md)). The final review's location rule (every folder a path passes through, links resolved; all three files in `verify` and `require`; `outside`) has its own harness, [`mutate_factory_backup.py`](../firmware/cardputer/scripts/mutate_factory_backup.py), which first requires the unmodified tests to pass: 27 mutants, 25 killed, two equivalent (`verify` skipping the location reasons when the image already has a problem: it refuses either way, with fewer reasons; and `Path.exists` for `os.path.exists`, which agree from Python 3.13 and differ before it) [V]. Neither the rule nor Git's check here sees a work tree whose `.git` lives elsewhere (`GIT_DIR`, `core.worktree`, a bare repository that manages the home folder). Whether esptool v5.4.0 on a real device prints exactly what the fake prints is [HW].

## How to run the command blocks

- Use Terminal with zsh (or bash). **Blocks contain no comments.** Interactive zsh doesn't treat `#` as a comment by default, so a pasted comment becomes arguments. Every explanation is in the text around the blocks.
- Paste one block, then compare its output with **Expect** before going on.
- Placeholders are UPPERCASE: `/ABSOLUTE/PATH/TO/TANDEM`, `/ABSOLUTE/PATH/TO/TOOLS`, `/ABSOLUTE/PATH/TO/PRIVATE/EVIDENCE`, `/ABSOLUTE/PATH/TO/LAB/BACKUP/mac.txt`, `/dev/cu.usbmodemXXXX`, `/Volumes/TANDEM`, `/dev/diskN`, and `'/ABSOLUTE/PATH/TO/SECOND/PRIVATE/COPY'` (keep its quotes). Replace them before pressing Enter.
- Every command that talks to the device names its port as `"${PORT:?set PORT first}"`: if `PORT` isn't set in this window, the shell stops the whole line before anything runs.
- Output paths are absolute (`$EV/...`). Each flash write logs to a new, empty file that `mktemp` creates with the time and a unique suffix in its name (`W=...`), so a chain that stopped before the write leaves its log empty: `tail` then prints nothing, and never an earlier attempt's `Hash of data verified.` (A name from the time alone isn't enough: two attempts in the same second would share it, as the dry run showed.)
- **Before every download-mode step** (stages 1, 3, 10, 11, and the recovery path): see [below](#before-every-download-mode-step). GNU coreutils first on `PATH` don't matter here: copies use `/bin/cp`; `shasum`, `diskutil` and `dot_clean` are macOS tools.
- **Evidence** goes to `$EVROOT/hardware-session-1/<UTC time>/`: logs, JSON records, images, photos, and the factory backup. `EVROOT` is a private folder **outside any Git checkout or worktree**, chosen by the owner, and not synced or shared (not iCloud's Desktop and Documents, Dropbox or another cloud folder): the backup is never uploaded. Not `private/` in a clone: removing a worktree (`git worktree remove`, which needs no `--force` when only ignored files are in it) or `git clean -x` deletes ignored files without asking, and ignoring a folder doesn't back it up. `factory_backup.py` refuses evidence inside a Git work tree: the target record, the image and the backup record, if any folder its path passes through (links resolved) is in one. The evidence-folder block below checks the folder by that same rule (`factory_backup.py outside`) and with Git, before creating the session folder. Access stays with your user: each session folder is created with mode 700, and `verify` makes the image and the record read-only. The folder stage 1 creates is the **original**: it stays where it is, whole and unedited, for every later session. A verified **second copy** of the whole folder on separate private storage is encouraged ([how](#the-second-copy-of-the-evidence)). Never put a MAC, serial number or port name into an issue, PR or tracked file. Photos show only the example adventure.
- **Approvals (session 1):** each stage marked **Approval** is a separate go/no-go by the owner. An approval covers one stage only: never its retry, a rollback, or the next stage. Later sessions: [bounded approval](#later-sessions-bounded-approval-and-checkpoints).
- **Dry run (2026-12-10, no device):** every block was pasted, in order, into an interactive `zsh -f` in a fresh clone at another path. A fake device stood behind the esptool commands, `diskutil` was a stub, and a scratch folder stood in for the card. The monitor block was replaced by a synthetic log. The build, digests, merged images, gate, writes and summary ran as written. That checks the commands' syntax and paths, not the device's behaviour [HW]. The blocks changed after review 3 were dry-run again the same way. After review 4, all 34 blocks parse in zsh and bash (`zsh -n`, `bash -n`); stage 4's copy-and-manifest block, stage 8's comparison and stage 9's summary ran in a `zsh -f` against a scratch card folder and synthetic logs, with only a stub `diskutil` on `PATH`. Since the follow-up review, `card_manifest.py` accepts only a mounted volume, so on a scratch folder it now refuses, as intended; stage 4's block was pasted into an interactive `zsh -f` with `CARD` unset, and every line naming the card stopped without writing. The other new stage 4 blocks run `diskutil list` and `card_check.py`, which were not run against any disk this round: `card_check.py` is tested against a fake `diskutil` only, and its key names for a card reader are [?][HW]. **2026-12-12 (factory backup round):** all 39 blocks parse in zsh and bash. In an interactive `zsh -f`, from a scratch clone of the branch, with `TOOLS` pointing at a stand-in folder (the real esptool for `version` and `merge-bin`, a fake device for everything else, a stub `pio` that copied a real build of `e3cae1a`), the blocks were run as written from session setup through stage 3: setup, evidence folder, deny list, identify, the backup and `backup_ok`, stage 2 and the stage 3 write. Then the negative paths: the backup block run again stops before any device contact; a modified backup image and a missing record each stop the stage 3 chain before `write-flash`, and the timestamped log shows no earlier success; a `verify-flash` mismatch leaves no record and every write refuses; the retry block moves a failed attempt's files, and refuses once a verified record exists (that guard was added because this dry run moved a verified image); a failed read exits 2 with no image. That checks the commands, paths and exit handling, not esptool's real output or the device [HW]. **After the independent review (2026-12-12):** all 42 blocks parse in zsh and bash, and the dry run was repeated with the new blocks: an `EVROOT` inside a checkout stops with no session folder; stage 2's build and failed-build blocks refuse after a success; the recovery port blocks write to their own folder; and, after the switch to `mktemp` log names, a refused write in the same second as a successful one shows an empty log, not the earlier `Hash of data verified.` (with time-only names it showed the earlier one). **Final review (2026-12-12):** all 43 blocks parse in zsh and bash. The new [second-copy](#the-second-copy-of-the-evidence) block ran as written in an interactive `zsh -f`, against evidence made by the real `identify` and `verify` with a fake device: a copy and a second dated copy (`require: OK` on each); a placeholder `COPY` and a `COPY` inside a checkout (`exit 1`, nothing copied); a `COPY` reached through a link in a checkout (copied, then `require` refused); `EV` unset (the line stopped, in zsh and in bash). The original's files were unchanged apart from the check's logs. `backup_ok` ran in a later session's folder with `BK` naming session 1's (`OK`), and refused that folder inside a checkout. One defect found and fixed: `${EV:?}` inside `$(...)` stopped only the substitution, not the line (`cp` then failed, copying nothing); the guard is now on the line that copies. **After the independent review of those fixes (2026-12-12):** the evidence-folder and copy blocks, now with `outside` and the volume check, ran in an interactive `zsh -f` and in bash. An `EVROOT` through a link into a checkout, and one in a checkout Git refuses to open (`GIT_TEST_ASSUME_DIFFERENT_OWNER=1`), were refused before anything was created; a `COPY` on the original's volume, `COPY=$EV` and the placeholder stopped with nothing copied. The volume comparison ran only where it refuses (every scratch folder was on one volume). With it substituted: a copy, a folder with a space, a `COPY` in an unopenable checkout and one through a link in a checkout (both refused before copying), and `EV` unset behaved as written, and the window block still picked the original. All 43 blocks parse in zsh and bash, judged by error messages: `zsh -n` exits 1 without a message for any line that uses `!`.

### Before every download-mode step

PlatformIO's monitor keeps the port open, takes it exclusively, sets DTR and RTS when it opens it, and by default reconnects forever after a disconnect [V PlatformIO 6.2.0 `device/monitor`]. It must not be running while esptool talks to the device:

1. In the monitor's window, press Ctrl+C until it is back at the shell prompt.
2. Enter download mode (stage 1, step 2), then check that nothing else holds the port:

   ```sh
   lsof "${PORT:?set PORT first}"
   echo "lsof exit $?"
   ```

   **Expect:** no other lines, then `lsof exit 1`. A listed process holds the port: quit it first.

The monitor reconnects only where the device is power-cycled without download mode: stages 5 to 9 and the later stages. Stage 10's uses `--no-reconnect`. Either way, quit it before download mode.

### Session setup (every Terminal window)

`TOOLS` is the folder that holds the pinned PlatformIO packages (`platformio/`) and PlatformIO Core's venv (`pio-venv/`): the `.cache` folder of the checkout where the firmware README's one-time setup ran. One installation serves every checkout and worktree ([firmware README](../firmware/cardputer/README.md#build)), so use the existing one rather than downloading another; in a fresh clone set up by the README it is `$REPO/.cache`. The repository can be any clean checkout of the commit you mean to test.

```sh
cd /ABSOLUTE/PATH/TO/TANDEM
REPO="$(git rev-parse --show-toplevel)"
FW="$REPO/firmware/cardputer"
TOOLS=/ABSOLUTE/PATH/TO/TOOLS
EVROOT=/ABSOLUTE/PATH/TO/PRIVATE/EVIDENCE
ESPTOOL="$TOOLS/platformio/packages/tool-esptool/esptool"
PIO="$TOOLS/pio-venv/bin/pio"
GATE="$FW/scripts/device_gate.py"
BACKUP="$FW/scripts/factory_backup.py"
card_ok() { python3 -I "$FW/scripts/card_check.py" volume --card "${CARD:?set CARD first}" --target "$EV/${CARD_TARGET:-card-target.json}" --manifest "$EV/${CARD_MANIFEST:-card-manifest-before.json}" > "$EV/card-volume-$(date -u +%Y%m%dT%H%M%SZ).json"; }
backup_ok() { python3 -I "$BACKUP" require --target "$EV/target.json" --image "${BK:-$EV}/factory-flash.bin" --record "${BK:-$EV}/factory-backup.json" > "$EV/backup-require-$(date -u +%Y%m%dT%H%M%SZ).json"; }
export PLATFORMIO_CORE_DIR="$TOOLS/platformio"
export PLATFORMIO_SETTING_ENABLE_TELEMETRY=no
"$ESPTOOL" version
"$PIO" --version
git -C "$REPO" status --short
git -C "$REPO" log -1 --format='%H %cs %s'
```

- **Expect:** `esptool v5.4.0` and `5.4.0`; `PlatformIO Core, version 6.2.0`; no output from `git status` (a clean tree); the commit you mean to test.
- **Stop if** the tree isn't clean: the build would be `.dirty` and its digest tied to no commit. **Stop if** either tool is missing or another version: `TOOLS` is wrong, or the README's setup hasn't run.
- The gate and the backup check run the esptool in `$PLATFORMIO_CORE_DIR`, the same one as `$ESPTOOL`.
- **`backup_ok`** starts every flash-write chain (stages 3 and 10, and the recovery path). It reads only files: `$EV/target.json`, and stage 1's `factory-flash.bin` and `factory-backup.json` in `BK`, which is `$EV` unless set. Nothing is written unless they agree ([layer 6](#wrong-device-protection)). It logs its verdict to `$EV/backup-require-<time>.json`. **A later session** works in a new evidence folder: it copies session 1's `target.json` into it byte for byte (`/bin/cp`) and sets `BK` to session 1's evidence folder, so the one backup is checked where it is. Never move, rename or edit session 1's folder or anything in it, and never point `BK` at a copy: `BK` names the original. A [second copy](#the-second-copy-of-the-evidence) elsewhere is encouraged; it is a spare, not what the writes check.
- **`card_ok`** is for the later stages that change the card on the Mac. Each of their write blocks starts with it, so nothing is written unless `CARD` meets all of these (`card_check.py volume`, read-only):
  - it is a FAT volume, on the only external disk;
  - that disk has the reader-and-card device properties recorded in stage 4 (the media name, size, bus and the like). Another card of the same size in the same reader passes this;
  - it still holds stage 4's sentinel. That is what ties it to this card's contents; a clone of the card would pass too.
- **If stage 4 was started again under new record names,** set them before `card_ok`, for example `CARD_TARGET=card-target-2.json` and `CARD_MANIFEST=card-manifest-before-2.json`.

The first window creates the evidence folder, once. It checks `EVROOT` twice before the session's folder exists: [`factory_backup.py outside`](../firmware/cardputer/scripts/factory_backup.py) applies the backup check's own rule (no folder the path passes through, links resolved, may be in a Git work tree, and it doesn't depend on Git opening the checkout), then Git's own check. Either stops the line; Git's needs the folder, so an empty `hardware-session-1` folder may be left after it:

```sh
python3 -I "${BACKUP:?run the session setup first}" outside "${EVROOT:?set EVROOT first}/hardware-session-1" > /dev/null && mkdir -p "$EVROOT/hardware-session-1" && ! git -C "$EVROOT/hardware-session-1" rev-parse --is-inside-work-tree > /dev/null 2>&1 && EV="$EVROOT/hardware-session-1/$(date -u +%Y%m%dT%H%M%SZ)" && mkdir -m 700 "$EV" && echo "$EV"
echo "exit $?"
```

**Expect:** `factory_backup: outside: OK, 1 path(s) outside any git work tree`, the new folder's path and `exit 0`. `exit 1` with `REFUSED:` lines, or with no path: `EVROOT` is in, or reached through, a checkout; choose another. `BACKUP: run the session setup first` or `EVROOT: set EVROOT first`: the line stopped before anything ran. `exit 2` with `outside takes absolute paths only`: `EVROOT` must be an absolute path.

Every other window, or after a restart, picks up the newest folder. Check that the printed path is the session's:

```sh
EV="$(ls -d "$EVROOT"/hardware-session-1/2* | tail -n 1)"
echo "$EV"
```

The deny list: copy the lab device's MAC record into the session. cardputer-lab's backup procedure keeps one `mac.txt` per backup folder.

```sh
/bin/cp /ABSOLUTE/PATH/TO/LAB/BACKUP/mac.txt "$EV/deny-macs.txt"
python3 -I -c 'import sys; print(sum(1 for l in open(sys.argv[1]) if l.strip() and not l.startswith("#")), "MAC(s) on the deny list")' "$EV/deny-macs.txt"
```

- **Expect:** `1 MAC(s) on the deny list`.
- With no MAC record for the lab device, write a file with only a comment instead, and keep the lab device unplugged: `echo '# no other device recorded' > "$EV/deny-macs.txt"`.

## Stages

| # | Stage | Writes | Approval |
|---|---|---|---|
| 0 | Before the session | nothing | — |
| 1 | Identify the device | nothing (reads in download mode) | **yes**: opens the serial port |
| 2 | Build and record digests | nothing on the device | — |
| 3 | Write the game (merged image) | **the device's flash** | **yes** |
| 4 | Prepare the SD card | **the SD card** (formatting erases it) | **yes** |
| 5 | First boot and display | nothing (the game writes nothing without a card) | **yes**: runs new firmware, opens the serial port |
| 6 | SD access and content loading | nothing: the game only reads the card (the first action that saves creates `/tandem/saves/...`, stage 7) | **yes** |
| 7 | Keyboard | saves, as play does; the first creates `/tandem/saves/...` | with 6 |
| 8 | Save and load across a power cycle | saves | with 6 |
| 9 | Memory, stack and frame timing | saves, as play does (a fourth power-up and two minutes of play, then the logs) | with 6 |
| 10 | Diagnostics build (optional) | **the device's flash**, then `/tandem/saves/_diag/` | **yes**, per write |
| 11 | Close: status register and evidence | nothing (reads in download mode) | **yes**: opens the serial port |

### Stage 0: before the session (host only, no device)

Nothing here touches a device or a disk.

1. **The source:** a clean checkout of the commit to test, at `main` after the owner's last merge unless the owner names another. Stage 2 builds it; the firmware is never taken from another build.
2. [Session setup](#session-setup-every-terminal-window), the evidence folder and the deny list, in that order. **Expect** what each block says.
3. Unplug the lab Cardputer from this Mac. Close every serial monitor and esptool window.
4. Remove the Cap LoRa-1262 from the new device if it is fitted (switch off first).
5. Have a data-capable USB-C cable (no hub), a USB card reader, the microSD card for stage 4 (see [the card](#the-target-and-its-exception)), and a phone for photos. If you can, also a folder on separate private storage for [the second copy](#the-second-copy-of-the-evidence) of the evidence (`COPY`).

**Ready for stage 1** when: the setup printed esptool 5.4.0 and PlatformIO 6.2.0 and a clean tree; `echo "$EV"` names this session's new folder under `$EVROOT/hardware-session-1/`, outside any checkout, holding only `deny-macs.txt`; the deny list holds the lab device's MAC (or the comment line, with the lab device unplugged); only the new device will be connected. Stage 1 needs the owner's approval: it opens the serial port.

### Stage 1: identify the device (read-only) — **Approval:** opens the serial port

1. List the ports before the device is connected:

   ```sh
   ls /dev | grep cu.usbmodem > "$EV/ports-before.txt"
   cat "$EV/ports-before.txt"
   ```

   **Expect:** no line, or only devices you can name. No other Cardputer may be connected.

2. **Download mode:** side switch off, hold G0, connect USB-C, release G0. The screen stays dark.

3. List again and compare:

   ```sh
   ls /dev | grep cu.usbmodem > "$EV/ports-after.txt"
   diff "$EV/ports-before.txt" "$EV/ports-after.txt"
   ```

   **Expect:** exactly one new line, `> cu.usbmodem...`. That is the target's port. **Stop if** none or more than one appear.

4. Identify. Replace `XXXX` with the new port's suffix:

   ```sh
   PORT=/dev/cu.usbmodemXXXX
   echo "$PORT" > "$EV/port.txt"
   python3 -I "$GATE" identify --port "${PORT:?set PORT first}" --deny-mac-file "$EV/deny-macs.txt" --out "$EV/target.json" > "$EV/identify.json"
   echo "exit $?"
   ```

   - **Expect:** `device_gate: identify: OK, target <MAC> on <PORT>` and `exit 0`. `$EV/identify.json` shows `"chip"` starting `ESP32-S3`, `"flash_size": "8MB"`, `"flash_manufacturer": "c8"` (GigaDevice, per the lab's records [S]), `"layout": "factory"`, `"partition_table_md5": "valid"`, and partitions `nvs`, `otadata`, `phy_init`, `factory`.
   - **Record:** `flash_status` and `quad_enable`. QE is bit 9 of the two-byte status value (status register 2, bit 1, on GigaDevice parts): `0x0200` means set, `0x0000` clear. Either is fine before the first write: the factory demo is built for DIO [V UserDemo `sdkconfig.defaults`] and may never have set it. Also `partition_table_sha256`: the published `ADV-V0.3` image's table sector is `45243667c992f4a759d67ddd21c52b130d7fec406b337d2dba24377a599e7f5f`.
   - **Stop on** `exit 1`: read the `REFUSED:` lines. A filesystem partition or a deny-listed MAC means this is not the new device. A malformed table (`not recognised`, `MD5`, `aligned`, `overlaps`, `beyond the 8 MB flash`, `below 0x9000`) is never accepted: report it. **Stop on** `exit 5`: no device in download mode on that port. Never edit the gate or its inputs to get past a refusal.
   - **Only two refusals have an owner override, each the owner's decision after reading `$EV/identify.json`,** and each a re-run of this read-only step:
     - `not the known factory layout` alone: the table is well formed and has no filesystem partition, but it isn't M5Stack's factory layout (`layout_differences` lists how). If the device is new and the listed partitions look legitimate (for example a newer factory demo), the owner may accept it:

       ```sh
       python3 -I "$GATE" identify --port "${PORT:?set PORT first}" --deny-mac-file "$EV/deny-macs.txt" --accept-unexpected-layout --out "$EV/target.json" > "$EV/identify-accepted.json"
       echo "exit $?"
       ```

       **Expect:** `exit 0` and `unexpected layout accepted by the owner (recorded)`. The record carries `"unexpected_layout_accepted": true` and the differences; the stage 11 report mentions them. Any other refusal still stops the session.
     - `erased` alone: only for a device known to be blank, the same block with `--accept-erased-table` in place of `--accept-unexpected-layout` (recorded as `erased_table_accepted`). An erased table proves nothing about the rest of the flash.

5. **Back up the factory flash and verify it** (owner decision, 2026-12-12: a prerequisite to the first write). Read-only, in one chain, so each step runs only if the one before it succeeded:
   - it refuses to start if an earlier attempt left `factory-flash.bin` or `factory-backup.json` in `$EV` (an `exit 1` with no other output): a backup is never overwritten;
   - the wrong-device gate confirms the target recorded above;
   - esptool reads all 8 MiB into `factory-flash.bin` (about 30 s to a few minutes, no output on screen; esptool's goes to `read-factory.log`);
   - [`factory_backup.py verify`](../firmware/cardputer/scripts/factory_backup.py) checks that the image is exactly 8,388,608 bytes, that its partition-table sector is the one `identify` read, that `target.json`, the image and the record are outside any Git work tree (links followed) and that esptool is 5.4.0; it confirms the device is still the target, runs esptool's `verify-flash` (the chip hashes its own flash and esptool compares the digest with the file's), checks that the image didn't change meanwhile, makes it read-only, and only then creates the record `factory-backup.json`.

   No step after a failure runs, and only a complete success creates the record. The second block only reads files: it shows whether the evidence is complete, as every later write will check it.

   ```sh
   [ ! -e "$EV/factory-flash.bin" ] && [ ! -e "$EV/factory-backup.json" ] && python3 -I "$GATE" check --port "${PORT:?set PORT first}" --target "$EV/target.json" --deny-mac-file "$EV/deny-macs.txt" > "$EV/check-before-read.json" && "$ESPTOOL" --chip esp32s3 --port "${PORT:?set PORT first}" --before no-reset --after no-reset read-flash 0 ALL "$EV/factory-flash.bin" > "$EV/read-factory.log" 2>&1 && python3 -I "$BACKUP" verify --port "${PORT:?set PORT first}" --target "$EV/target.json" --deny-mac-file "$EV/deny-macs.txt" --image "$EV/factory-flash.bin" --out "$EV/factory-backup.json" > "$EV/factory-backup-verify.json"
   echo "exit $?"
   ```

   ```sh
   backup_ok
   echo "backup_ok exit $?"
   ```

   - **Expect:** `device_gate: check: OK, ...`; then `factory_backup: verify: OK, 8388608 bytes, sha256 <64 hex digits>, target <MAC>` and `exit 0`; then `factory_backup: require: OK, ...` and `backup_ok exit 0`.
   - **Record** the image's SHA-256 (it is also `"sha256"` in `factory-backup.json`) in the private session notes only, not in an issue. Keep `target.json`, `factory-flash.bin` and `factory-backup.json` together, in `$EV`, where they are. Then, if you can, make [the second copy](#the-second-copy-of-the-evidence) before the first write.
   - **Stop on** any other `exit`. Nothing was written to the device, and no backup record exists, so stage 3 can't start. What the exit means:
     - `exit 1` with no other output: either files from an earlier attempt are in `$EV` (`ls "$EV"`; see the retry below), or esptool's read hit a serial error, such as USB dropping mid-read (`tail -n 5 "$EV/read-factory.log"`; the read leaves no image then);
     - `REFUSED:` lines from `device_gate` (wrong device, deny list) or from `factory_backup` (an image of the wrong length, another partition table, inside a Git work tree, an esptool other than 5.4.0, `verify-flash` didn't match, the image changed): read them and report;
     - `exit 2` with no `REFUSED:` line: the read failed (`tail -n 5 "$EV/read-factory.log"` says why), or a script printed a usage error above it;
     - `exit 3`: esptool isn't where `PLATFORMIO_CORE_DIR` says (`TOOLS`);
     - `exit 4`: a file in `$EV` couldn't be read or written; no record was made;
     - `exit 5`: no device in download mode on that port.
   - **Retry:** a new read is a new approval. First move the failed attempt's files into their own folder, keeping them as evidence, then run the block again:

     ```sh
     F="$EV/failed-backup-$(date -u +%Y%m%dT%H%M%SZ)"
     [ ! -e "$EV/factory-backup.json" ] && mkdir "$F" && for f in check-before-read.json read-factory.log factory-flash.bin factory-backup-verify.json; do [ ! -e "$EV/$f" ] || /bin/mv "$EV/$f" "$F/"; done
     echo "exit $?"
     ls -l "$F"
     ```

     **Expect** `exit 0` and the moved files listed. `exit 1` and `ls` finding no such folder: `factory-backup.json` exists, so the backup was verified and nothing may be moved; run `backup_ok` instead. Never move or edit `factory-backup.json` or the image beside it.
   - Never add `--no-stub` (the ROM read path has no digest check) or `--diff` [S: cardputer-lab backup guide, esptool 5.7.0]. Never write `factory-flash.bin` to any device (see [the target](#the-target-and-its-exception)).
   - The backup holds this device's 8 MiB of flash as read on the day. It holds no eFuses and no flash status register, and nothing personal, but it is device-specific: it stays in the private evidence folder (and its verified second copy), never in a checkout.

The device can stay connected in download mode through stage 2.

#### The second copy of the evidence

Host only; no device. Recommended after stage 1, before the first write, and again at the close (stage 11).

The folder stage 1 created (`$EV`) is the **original**: it stays where it is, unmoved and unedited, with the image and the record read-only, and every later write checks the backup in it (a later session's `BK` names it). A complete, verified **second copy** of the whole folder, on other storage, keeps the evidence if this Mac's disk is lost. Choose a folder `COPY` for it on an external disk you control (the block can't tell a second volume of this Mac's disk, or a disk image stored on it, from another disk): outside any Git checkout, not synced or shared (the backup is never uploaded), and not the session's SD card. An APFS disk keeps the read-only modes; whether another format does is [?]. Before copying anything the block checks `COPY`: it must be an existing folder on another volume than the original (so neither inside it nor beside it; a link is judged by where it leads), outside every Git work tree by `factory_backup.py outside`'s rule and by Git's. Each run makes a new dated folder `copy-of-<session>-<time>`, a name the window block's `2*` never picks up, and changes nothing in the original except a log of its check. Keep the placeholder's quotes: a disk name with a space (`/Volumes/My Disk/...`) then still works:

```sh
COPY='/ABSOLUTE/PATH/TO/SECOND/PRIVATE/COPY'
C="$COPY/copy-of-$(basename "$EV")-$(date -u +%Y%m%dT%H%M%SZ)"
[ -d "${EV:?set EV first}" ] && [ -d "$COPY" ] && [ "$(/usr/bin/stat -L -f %d "$COPY")" != "$(/usr/bin/stat -L -f %d "$EV")" ] && python3 -I "${BACKUP:?run the session setup first}" outside "$COPY" > /dev/null && ! git -C "$COPY" rev-parse --is-inside-work-tree > /dev/null 2>&1 && [ ! -e "$C" ] && /bin/cp -R -X -p "$EV" "$C" && diff -r "$EV" "$C" && python3 -I "$BACKUP" require --target "$C/target.json" --image "$C/factory-flash.bin" --record "$C/factory-backup.json" > "$EV/copy-require-$(date -u +%Y%m%dT%H%M%SZ).json" && echo "$C"
echo "copy exit $?"
```

- **Expect:** `factory_backup: outside: OK, ...`; no `diff` output; `factory_backup: require: OK, 8388608 bytes, sha256 ...` with the SHA-256 of stage 1; the copy's path; `copy exit 0`. `diff -r` compares every file's bytes and lists any file only one side has, so the copy holds the whole folder as it was; `require` shows its backup is complete and consistent on its own. Note the copy's path in the private session notes.
- **Then eject the copy's disk** (Finder's Eject) and keep it away until stage 11's copy: stage 4 erases an external disk and wants no other one attached.
- **Stop on** any other `exit`. Nothing in the original was changed (beyond that log), so delete nothing there, and note what was printed. `exit 1` with no output: `COPY` isn't an existing folder, or it is on the same volume as the original (choose a folder on another disk), or `BACKUP` isn't set (then `BACKUP: run the session setup first` is printed), or Git says it is in a work tree, or a copy of that name exists; nothing was copied. `REFUSED:` lines from `outside`: `COPY` is in, or reached through, a checkout; nothing was copied. `exit 2` with `outside takes absolute paths only`: give `COPY` as an absolute path. `diff` lines or a `cp` error: the copy is incomplete; it is only a copy, so it may be deleted and the block run again. On a disk formatted other than APFS (exFAT, FAT), `cp -p` may fail to set the modes and stop the block [?]: APFS is the tested case. macOS may ignore ownership on external disks [I], so the copy is protected by who holds the disk, not by its modes.
- **The copy is a spare.** Never edit it, and never point `BK` at it. If the original is ever lost or damaged, every write's `backup_ok` refuses: stop there. Whether a copy becomes the original is the owner's decision, after its SHA-256 matches the one in the private session notes.

### Stage 2: build and record digests (host only)

```sh
[ ! -e "$EV/build.log" ] && rm -rf "$FW/.pio/build" && "$PIO" run -d "$FW" -e cardputer -e cardputer-diag > "$EV/build.log" 2>&1
echo "exit $?"
grep -E 'firmware version|engine_guard: tandem-engine compiled|Image check' "$EV/build.log"
```

- **Expect:** `exit 0`; twice `tandem firmware version: 0.1.0+g<commit>` with **no** `.dirty`; twice `engine_guard: tandem-engine compiled from <this checkout>/engine`; twice `Image check: ... sha256 ...`; no `Image check FAILED`. A few minutes with a warm cache. (`exit 1`: a `build.log` from an earlier run is already there, and the lines shown are that run's, not a new build; see below.)
- **Stop on** `.dirty`, a failed check, or a build error.

Make both merged images from the build, with the image headers kept exactly as built. `keep` gives the same bytes PlatformIO's own upload writes. PlatformIO builds the bootloader from the framework's `bootloader_qio_80m.elf` with a DIO header, and its upload passes `--flash-mode dio --flash-freq 80m --flash-size 8MB`, which are the build's own header values [V `platform-espressif32` 8.0.0 `builder/main.py`, the framework's `platformio-build.py`, headers read from the build]. Passing `--flash-mode qio` instead, as the firmware README did before this session, would rewrite the bootloader's header.

The block is one chain: if any step fails, nothing after it runs, so no `SHA256SUMS` exists for a set of images that isn't complete.

```sh
B="$FW/.pio/build"
BOOTAPP="$TOOLS/platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"
[ ! -e "$EV/SHA256SUMS" ] &&
  "$ESPTOOL" --chip esp32s3 merge-bin --output "$EV/tandem-game-merged.bin" --flash-mode keep --flash-freq keep --flash-size keep 0x0 "$B/cardputer/bootloader.bin" 0x8000 "$B/cardputer/partitions.bin" 0xe000 "$BOOTAPP" 0x10000 "$B/cardputer/firmware.bin" &&
  "$ESPTOOL" --chip esp32s3 merge-bin --output "$EV/tandem-diag-merged.bin" --flash-mode keep --flash-freq keep --flash-size keep 0x0 "$B/cardputer-diag/bootloader.bin" 0x8000 "$B/cardputer-diag/partitions.bin" 0xe000 "$BOOTAPP" 0x10000 "$B/cardputer-diag/firmware.bin" &&
  /bin/cp "$B/cardputer/firmware.bin" "$EV/tandem-game-app.bin" &&
  /bin/cp "$B/cardputer-diag/firmware.bin" "$EV/tandem-diag-app.bin" &&
  /bin/cp "$B/cardputer/image-check.json" "$EV/image-check-game.json" &&
  /bin/cp "$B/cardputer-diag/image-check.json" "$EV/image-check-diag.json" &&
  (cd "$EV" && shasum -a 256 tandem-game-merged.bin tandem-diag-merged.bin tandem-game-app.bin tandem-diag-app.bin > SHA256SUMS) &&
  chmod 400 "$EV"/tandem-*.bin "$EV/SHA256SUMS"
echo "exit $?"
cat "$EV/SHA256SUMS"
grep -c '"failures": \[\]' "$EV/image-check-game.json" "$EV/image-check-diag.json"
```

- **Expect:** each `merge-bin` ends `Wrote 0x... bytes ... ready to flash to offset 0x0` (about 0xC1000, 790 KB: 0xC0C20 and 0xC2710 at `e3cae1a`); `exit 0`; four lines in `SHA256SUMS`. `tandem-game-app.bin` and `tandem-diag-app.bin` have the SHA-256 values of the `Image check:` lines in `build.log`. Both image-check files report `1` (no failures).
- **Stop on** any other `exit`: read the error above it. (`exit 1` alone: a `SHA256SUMS` from an earlier run is already there.)
- **Running stage 2 again** in the same evidence folder (after a failed build or artifact block; stage 1's records stay where they are): move the failed run's files into their own folder, then run both blocks again. It refuses once `SHA256SUMS` exists, because then stage 2 succeeded:

  ```sh
  F="$EV/failed-build-$(date -u +%Y%m%dT%H%M%SZ)"
  [ ! -e "$EV/SHA256SUMS" ] && mkdir "$F" && for f in build.log tandem-game-merged.bin tandem-diag-merged.bin tandem-game-app.bin tandem-diag-app.bin image-check-game.json image-check-diag.json; do [ ! -e "$EV/$f" ] || /bin/mv "$EV/$f" "$F/"; done
  echo "exit $?"
  ls -l "$F"
  ```
- **Record:** the commit, the four digests, and that the tree was clean. Every commit has its own digests (the version string is in the image), and a Mac build differs from CI's Linux build. If the commit is one recorded in [embedded-platform.md, Sizes](research/embedded-platform.md#sizes), the app digests must equal the Mac digests recorded there (reproducible builds) [V for those commits on one Mac; for `e3cae1a`, two clean builds at two paths, 2026-12-12]. A digest recorded for another commit, a PR head for example, says nothing about this one.
- The writes below use these copies in `$EV`, never the build folder, so a rebuild can't change what is written.

### Stage 3: write the game — **Approval:** a flash write

The device must still be in download mode from stage 1. If it was unplugged since, enter download mode again (stage 1, step 2); `check` confirms it's the same device.

```sh
W="$(mktemp "$EV/write-game-$(date -u +%Y%m%dT%H%M%SZ)-XXXX")"
python3 -I "$GATE" check --port "${PORT:?set PORT first}" --target "$EV/target.json" --deny-mac-file "$EV/deny-macs.txt" > "$EV/check-before-write-game.json" && backup_ok && (cd "$EV" && shasum -a 256 -c SHA256SUMS) && "$ESPTOOL" --chip esp32s3 --port "${PORT:?set PORT first}" --before no-reset --after no-reset write-flash --flash-mode keep --flash-freq keep --flash-size keep 0x0 "$EV/tandem-game-merged.bin" > "$W" 2>&1
echo "exit $?"
tail -n 4 "$W"
```

- **Expect:** `device_gate: check: OK`, `factory_backup: require: OK`, four `OK` lines from `shasum`, `exit 0`, and `Hash of data verified.` in the log (esptool v5 verifies every write with an on-chip MD5 [V esptool v5.4.0 `cmds.py`]). About 10 s.
- **Stop on** any non-zero exit. A refusal or a digest mismatch wrote nothing. A `REFUSED:` line from `factory_backup` means the backup evidence is missing, incomplete or no longer matches: report it; never recreate, edit or move evidence to get past it. A failed or interrupted write: don't boot; see [Recovery](#recovery-path). Another attempt needs a new approval.

Record the status register right after the write (read-only, same approval):

```sh
grep -q 'Hash of data verified.' "$W" && python3 -I "$GATE" check --port "${PORT:?set PORT first}" --target "$EV/target.json" --deny-mac-file "$EV/deny-macs.txt" > "$EV/check-after-write-game.json"
echo "exit $?"
grep -E '"flash_status"|"quad_enable"' "$EV/check-after-write-game.json"
```

**Expect:** `exit 0` and the same `flash_status` as in stage 1: esptool doesn't change QE [I]. It runs only in the window of stage 3's write, after a verified write (`$W` is that write's log); otherwise it records nothing.

Leave download mode: unplug USB.

### Stage 4: prepare the SD card on the Mac — **Approval:** writes the card (formatting erases it)

Use a USB card reader. A built-in SD slot may report itself as internal [S], and then it isn't in the external listing the check relies on.

**What the card check ([`card_check.py`](../firmware/cardputer/scripts/card_check.py)) establishes:** that the disk being erased is the one whole disk that appeared when you plugged in the reader with the card, that no other external disk was attached then or at the erase, and that none of its recorded properties (media name, size, bus, partitions, volume UUIDs and the others in the record) changed in between. **What it can't establish:** that the disk is an SD card. A USB flash drive, or a card in another USB reader, reports the same properties, and the media name is usually the reader's, not the card's [I]. Your reading of the printed fields against the card in your hand, and disconnecting every other removable storage, remain the protections against that.

1. Disconnect every other removable storage from the Mac: USB sticks, external drives, other card readers. Unplug the card reader too. Then list the external disks:

   ```sh
   diskutil list external physical
   diskutil list -plist external physical > "$EV/disks-before.plist"
   ```

   **Expect:** no disk listed. **Stop if** one is: disconnect it and repeat this step.

2. Put the card into the reader, plug the reader in, wait a few seconds for it to mount, then list again and identify the one new disk:

   ```sh
   diskutil list external physical
   diskutil list -plist external physical > "$EV/disks-after.plist"
   python3 -I "$FW/scripts/card_check.py" identify --before "$EV/disks-before.plist" --after "$EV/disks-after.plist" --out "$EV/card-target.json" > "$EV/card-identify.json"
   echo "exit $?"
   ```

   - **Expect:** one disk listed, then `card_check: identify: OK, /dev/diskN: <media name>, <size> GB on USB; partitions: ...` and `exit 0`. The size fits the card's label (a 32 GB card shows about 31.9 GB), and the volume name is the card's.
   - **Note** the `/dev/diskN` and the volume name. If the card keeps its own volume name (no erase below), use it wherever this runbook says `/Volumes/TANDEM`.
   - **Stop on** `exit 1`: read the `REFUSED:` lines. Another external disk, or more or less than one new one, means start again at step 1 (these two steps only read). **Stop if** anything printed doesn't match the card in your hand.

3. Check the filesystem. Replace the volume path:

   ```sh
   CARD=/Volumes/TANDEM
   diskutil info "$CARD" | grep -E 'Device Node|File System Personality|Disk Size'
   ```

   **Expect:** a `Device Node` on the identified disk (`/dev/diskNs1`), and `MS-DOS FAT32` (FAT16 also works). exFAT (most cards over 32 GB) and APFS don't mount on the device [V ESP-IDF `ffconf.h` `FF_FS_EXFAT 0`].

4. **Format it unless it is a new, empty FAT card:** format it as FAT32 on MBR, which erases the whole disk. **The lab's former 16 GB card is always formatted** (after cardputer-lab has verified its migration and the owner has approved repurposing it), so none of its old files travel with the new device. So is any card that isn't FAT or has ever held anything else. Set `DISK` to the disk from step 2. The check runs in the same line as the erase, so nothing is erased unless the disk is the recorded one, alone, and unchanged:

   ```sh
   DISK=/dev/diskN
   python3 -I "$FW/scripts/card_check.py" check --disk "${DISK:?set DISK first}" --target "$EV/card-target.json" > "$EV/card-check-before-erase.json" && diskutil eraseDisk FAT32 TANDEM MBRFormat "${DISK:?set DISK first}"
   echo "exit $?"
   ```

   - **Expect:** `card_check: check: OK, /dev/diskN: ...`, then `diskutil`'s erase output, and `exit 0`. Then `CARD=/Volumes/TANDEM`.
   - **Stop on** a refusal: nothing was erased. The check refuses a `DISK` other than the recorded one, any other external disk attached, and any recorded property that changed (unplugging the reader can give the card a new identifier). Starting again takes steps 1 and 2 with a new record name, such as `card-target-2.json` (a record is never replaced), and the owner's go-ahead. So does a second erase: after one, the card's partitions differ from the record and the check refuses.

5. Copy the neutral example adventure, write a sentinel file, and record the card. `-X` skips macOS extended attributes, and `dot_clean -m` removes any `._*` files [V macOS `cp(1)`, `dot_clean(1)`]. The sentinel, at the card's top level and outside `/tandem`, holds 32 random hex digits: it stands for files the game must never touch. Another card prepared the same way would have a different one, so stage 8's comparison also shows that the card still holds stage 4's sentinel [I]; a clone of this card would match too, so that isn't proof of the physical card. [`card_manifest.py`](../firmware/cardputer/scripts/card_manifest.py) then records every file and folder on the card with its size and SHA-256 (read-only). It accepts only a volume mounted at `/Volumes/<name>`, and every line names the card as `${CARD:?set CARD first}`, so an unset `CARD` stops each line instead of writing or recording somewhere else:

   **The first line is a read-only check of the destination.** The writes after it run only if `CARD` meets all of these ([`card_check.py`](../firmware/cardputer/scripts/card_check.py) `volume`):
   - it is a FAT volume;
   - its disk has the device properties recorded in step 2 (the reader's media name, the size, the bus; an erase changes only the partitions);
   - no other external disk is attached.

   That binds the write to the reader and a card of that size, not to one physical card: your reading of step 2's fields against the card in hand does that. The manifest is made only if every step before it succeeded.

   ```sh
   python3 -I "$FW/scripts/card_check.py" volume --card "${CARD:?set CARD first}" --target "$EV/card-target.json" > "$EV/card-volume-stage4.json" &&
     mkdir -p "${CARD:?set CARD first}/tandem/adventures" &&
     /bin/cp -R -X "$REPO/content/example" "${CARD:?set CARD first}/tandem/adventures/" &&
     dot_clean -m "${CARD:?set CARD first}/tandem" &&
     python3 -I -c 'import secrets; print(secrets.token_hex(16))' > "${CARD:?set CARD first}/tandem-sentinel.txt" &&
     diff -r "$REPO/content/example" "${CARD:?set CARD first}/tandem/adventures/example" && echo CONTENT-OK &&
     python3 -I "$FW/scripts/card_manifest.py" create --card "${CARD:?set CARD first}" --out "$EV/card-manifest-before.json" > "$EV/card-manifest-create.json" &&
     find "${CARD:?set CARD first}/tandem" -print > "$EV/card-before.txt"
   echo "exit $?"
   cat "$EV/card-before.txt"
   diskutil eject "${CARD:?set CARD first}"
   ```

   **Stop on** a `REFUSED:` line from the volume check, or `exit` other than 0: nothing after the failure ran, so nothing was written to the card and no manifest was made. **Expect:** `card_check: volume: OK, /dev/diskN: ...` (the disk from step 2), `CONTENT-OK`; `card_manifest: create: 5 files, 3 folders, ...` (the four adventure files and the sentinel; more if the card wasn't erased and came with files of its own, which are then recorded too) and `exit 0`; `/tandem/adventures/example/` with `adventure.toml`, `archivist.toml`, `gardener.toml`, `walkthrough.toml`; no `saves` folder (the firmware creates it). Record the card's make, model and size (not its serial number). One sentinel is enough: the manifest already hashes every adventure file, so a second one inside the adventure folder would add nothing.

### Stage 5: first boot and display, no card — **Approval:** runs the new firmware, opens the serial port

1. Card **out**, side switch off. Connect USB. The game boots.
2. In a second Terminal window (session setup and the `EV` block first), start the monitor. Replace the port:

   ```sh
   PORT=/dev/cu.usbmodemXXXX
   "$PIO" device monitor -d "$EV" -p "${PORT:?set PORT first}" -b 115200 --dtr 0 --rts 0 -f time -f log2file
   ```

   - It logs to `$EV/logs/device-monitor-<date>-<time>.log` and reconnects when the device restarts [V PlatformIO 6.2.0 `device/monitor`]. The port is usually the same as in download mode [I]; if not, `ls /dev | grep cu.usbmodem`. Quit with Ctrl+C. Each new monitor run starts a new log file; stage 9 reads them all.
   - **Opening the port restarts the game**, even with `--dtr 0 --rts 0` (`rst:0x15 (USB_UART_CHIP_RESET)`; the status lines say `reset=usb`) [V: session 1's serial logs, five times, 2026-12-18 and 19; private]. So the logged boot is the restart that follows the open, not the power-up itself. A monitor already waiting (stages 6, 8 and 9) catches at most a fragment of the power-up's own boot; in session 1 those fragments raised no `problems` in stage 9's summary [V: session 1]. A monitor started or reconnected mid-play restarts the game. **The order that avoids this: start or reconnect the monitor, wait for the `boot` line with `reset=usb`, then play.**
   - This monitor reconnects, so it follows the planned power-ups of stages 5, 6, 8 and 9. Each reconnect restarts the game once, as above. Quit it before any download-mode step ([above](#before-every-download-mode-step)).
   - **Keep the Mac awake for the whole session:** on power, lid open, and `caffeinate -dims` running in another Terminal tab until the session ends. A sleeping Mac stops reading the port, and the firmware drops status lines (`dropped` above 0), which makes stage 9 `incomplete` [V: session 1, `dropped=124` after the Mac slept].

3. **Wait for the `boot` line with `reset=usb`** in the monitor: the monitor's open restarted the game, so the line is fresh. If it's missing (for example, sent before the monitor had the port again [I]), press **Enter** in the monitor: any input from the host repeats the `boot` line, then adds a current `ask` line ([format](../firmware/cardputer/README.md#status-lines)).

- **Expect, on screen:** "No SD card" with two lines of help and "Enter: try again.", in a 6 × 8 font, right way up, not mirrored; the version line at the bottom equals `fw=` and the build. Photograph it. The text is readable at arm's length [HW].
- **Expect, on serial:** `[tandem] status v=1 ev=boot ...` with `flash_refused=0 formats_refused=0`, a `boot=` id and `reset=usb` (the monitor's open restarted it; `poweron` is also fine), and, from firmware that reports the display, `disp_w=240 disp_h=135`; then `ev=ask`. Record `heap_total`, `heap_free`, `heap_largest` from the `boot` line.
- **Upside down, but otherwise right** (landscape, nothing clipped, `disp_w=240 disp_h=135`): the rotation the firmware sets (0) was confirmed upright on a device on 2026-12-20 [V: the owner's look and `disp_w=240 disp_h=135`, `daff25b`, [#25](https://github.com/skwid138/tandem/issues/25)], and 2 is the same landscape turned 180°. Upside down now means a regression: stop, record it with a photo, and report it. The fix is a rebuild, and no recovery is needed.
- **Failure:** a blank, white or garbled screen; wrong orientation (other than upside down, above) or colours, or `disp_w`/`disp_h` other than 240/135; a reboot loop (repeated `ev=boot` lines whose `up_ms` restarts near zero); `flash_refused` or `formats_refused` above 0. Then stop, keep the log and a photo, and use [Recovery](#recovery-path).

### Stage 6: SD access and content loading — **Approval** (covers stages 6–9)

1. Unplug USB. Insert the card. Connect USB. Keep the monitor running: it reconnects, which restarts the game once (stage 5). **Wait for the new `boot` line with `reset=usb` before choosing anything.**
2. **Expect:** within a couple of seconds, the library with one entry, "The Two Keys" (the firmware lists every adventure on the card, #2). Choose it (`1` or Enter): the title screen. On serial, `ev=boot` (a new `boot=` id; `reset=usb` after the monitor's reconnect, or `poweron`) then `ev=start` (the library scanned). Record `heap_free` and `heap_largest` of `start`.
3. Choose a role (`1`, or `;` `.` and Enter). **Expect:** the role's first scene; on serial `ev=slow` with `key_us` (the role load time) and the heap right after it.
- **Failure:** "No SD card" with the card in (mount or bus problem: unplug USB, reseat the card, connect again, once; then stop. Don't use the screen's Enter retry with the card being moved: that is a powered insertion); "The content folder is missing." or "No adventures: …" (the path on the card); the engine's error screen (record its text); a reboot.
- **Not in session 1: the retry path with a powered insertion.** Inserting the card while the device runs is excluded by the owner's decision (2026-12-11). The slot has no card-detect line, and whether a powered insertion is electrically safe is [HW]. It moves to a separately approved later stage, with the other card-while-running steps.

### Stage 7: keyboard

On the game's screens (the mapping table is in [docs/keyboard.md](keyboard.md); every key is checked with the diagnostics build in stage 10):

- Move through choices with bare `;` `.` and with Fn + `;` `.`; Enter selects. **In a scene, Enter shows the actions** once the text has appeared; then choose one with `;` `.` and Enter, or its digit [V: session 1].
- Bare `` ` `` and Fn + `` ` `` (Escape) open the in-game menu from a scene ([plan stage 5](hardware-validation-plan.md#stage-5-play-cardputer)). Elsewhere **Escape steps back one screen at a time**, so leaving a deep screen takes several presses [V: session 1].
- At a prompt, type a short answer quickly, with Backspace, and with Shift for capitals.
- Hold **Fn + an arrow**, and Backspace: they repeat after about half a second. **Bare `;` and `.` move one step and don't repeat**: they are characters, and only the arrows and Backspace repeat ([keyboard.md](keyboard.md#what-the-keys-do-in-the-game)) [V: session 1].
- Type as fast as you can for half a minute.
- **The first action that saves on a freshly prepared card pauses for over a second** [V: session 1: 1,246 ms for the first save, 57–131 ms after it]. That first save also creates the save folders, which is the likely cause [I]: on a card that already had saves, an adventure's first save into its own new folder took 238 ms, and 78–121 ms after it [V: a later hardware session, 2026-12-20, `911f512`]. A player may notice the pause. It isn't a keyboard finding. A first save over 2 s is a finding [I: a proposed bound].

**Expect:** every key acts once; no missed, doubled or stuck keys; nothing typed ends up in the wrong place. Responsiveness feels immediate, apart from that first save [HW: judgement; `key_max_us` in the play lines is the handling time]. **Failure:** write down which key, what happened, and whether Fn or Shift was held.

### Stage 8: save and load across a power cycle

1. Play a few actions into the role. Photograph the scene. Each action that saves gives an `ev=slow` line if it took 20 ms or more.
   - A save above 1 s is a finding, except the card's first save ([stage 7](#stage-7-keyboard)), which is one above 2 s.
2. Unplug USB. Wait 5 s. Connect USB. The monitor reconnects and restarts the game once (stage 5). **Wait for the new `boot` line with `reset=usb`** before choosing anything: it is stage 9's evidence of this power-up.
3. **Expect:** the library. Choose the adventure, then the role you played: it resumes where it was.
4. Unplug USB (the third power-up's run ends here; the monitor keeps waiting). Take the card out and put it into the Mac's card reader. List what the game wrote, and compare the whole card with stage 4's manifest:

   ```sh
   CARD=/Volumes/TANDEM
   find "${CARD:?set CARD first}/tandem" -type f -exec ls -l {} + > "$EV/card-after.txt"
   cat "$EV/card-after.txt"
   python3 -I "$FW/scripts/card_manifest.py" compare --card "${CARD:?set CARD first}" --before "$EV/card-manifest-before.json" > "$EV/card-manifest-compare.json"
   echo "exit $?"
   /bin/cp -R -X "${CARD:?set CARD first}/tandem/saves" "$EV/card-saves"
   diskutil eject "${CARD:?set CARD first}"
   ```

   **Expect:** `/tandem/saves/example/slot0/<role>.sav` and `slot1/<role>.sav` (the engine alternates slots, ADR-0004); `card_manifest: compare: OK, 8 entries unchanged; N file(s) in tandem/saves (listed, not judged)` (more entries if the card came with files of its own) and `exit 0`. The comparison leaves out, by exact name, what macOS itself writes on a mounted card: `.fseventsd`, `.Spotlight-V100`, `.Trashes`, `.TemporaryItems` (and `._` plus each) at the top level, and `.DS_Store` and `._.DS_Store` anywhere.

   **What this proves, and what it doesn't.** A clean comparison proves that every file outside `/tandem/saves` (the four adventure files, the sentinel, anything else on the card) has the same bytes as at stage 4, that no file or folder appeared or went outside `/tandem/saves`, and that the card still holds stage 4's sentinel (not proof of the physical card: a clone would match) [I]. Its evidence window is stages 5 to 8: stage 9's play and the diagnostics' test files (stage 10, all under `/tandem/saves/_diag/`) come after it and are not compared. It doesn't cover the filesystem below the file level (FAT tables, boot sector, timestamps, attributes, free space), a file rewritten with identical bytes, anything inside the left-out names, or whether the saves themselves are right: the resume in step 3 is the evidence for that. Session 1's card holds only Tandem, so this is a narrow baseline; the Launcher stages need a wider one (see [Later stages](#later-stages-not-session-1)).

- **Failure:** the role starts over after the power cycle; "Saving failed! Progress may be lost." with the card in; `exit 1` from the comparison: its `CHANGED:`, `ADDED:` and `REMOVED:` lines name each path outside `/tandem/saves`. Stop and report them; a path macOS created (another `._` file, for example) is still worth recording, with what you did on the Mac in between.
- The card pulled mid-game and power-loss durability are later stages ([plan stage 5 and 8](hardware-validation-plan.md#stages)).

### Stage 9: memory, stack and frame timing (from the logs)

1. USB unplugged, put the card back into the device. Connect USB: the fourth power-up. Wait for the new `boot` line with `reset=usb` (the monitor's reconnect restarts the game once, stage 5), then choose the adventure and the role you played: it resumes again.
2. Play on for at least two minutes with text appearing (the typewriter), without a power cycle, so that at least 12 `ev=play` lines are logged from this run (one every 10 s while playing; play a little longer to be safe).
3. In the second window, quit the monitor (Ctrl+C), and judge every log of the session as session 1's evidence. Run this before stage 10: the diagnostics build logs to the same folder, and its software reset (`sw`) is not a session 1 power-up.

   ```sh
   python3 -I "$FW/scripts/status_summary.py" --session 1 "$EV"/logs/device-monitor-*.log > "$EV/status-summary.json"
   echo "exit $?"
   cat "$EV/status-summary.json"
   ```

- **Expect:** `status_summary: session 1: complete`, `exit 0`, no `problems`. `session.boots` lists every boot id the logs show, from any line (so also a boot whose boot line was lost), with its reason: at least four, one for each power-up of stages 5, 6, 8 and 9, mostly `usb` because the monitor's open or reconnect restarted the game (session 1 logged 4 `usb` and 1 `poweron` [V: session 1]), and one more for each extra power cycle or monitor start. `evidence` shows what session 1 needs: `boots_with_reset` at least 4, `boot_lines` and `starts` and `slow_lines` at least 1 (stages 5 and 6), `play_by_boot` with one boot of at least 12 `lines` and `frames` above 0 (this stage), `dropped` 0. A line repeated exactly (an ask's replay, or a log read twice) counts once; `repeated_lines` says how many.
- **`session 1: problems`, `exit 1`:** a fault, named in `problems`: a crash, watchdog, brownout or unknown reset (from `reset=`, or a `[tandem] last reset` line), any other reset that isn't `poweron` or `usb` (`sw`, `ext`, `deepsleep`, `jtag`, `sdio`: the game build never restarts itself, and the diagnostics build comes later), refused writes, a low stack, a `.dirty` build, a status line that didn't parse. Stop and report it with the log lines; don't go on to stage 10.
- **`session 1: incomplete`, `exit 1`:** no fault was found, but `session.missing` names evidence the logs don't hold. Too few play lines in one run, no frames in that run, or no slow line: start the monitor again (stage 5's block). That restarts the game: choose the adventure and the role again (a slow line) and play at least two minutes from that boot, then quit the monitor and run this block again; the summary only reads the logs. Fewer than 4 boots, or no boot or start line: that stage's lines were lost (nothing was reading the port when they were sent) and can't be recovered. `dropped` above 0: lines the firmware couldn't send while nothing read the port are missing. Either way, record which evidence is partial in the report. The session may go on to stages 10 and 11.
- **`no slow line` alone, after role loads that did happen** (closeout review N6): a `slow` line is printed only when a key took 20 ms or more, so a role load faster than that leaves none. Then the missing line is not lost evidence: record "role load under 20 ms" and the play lines' `key_max_us`, and report it. Whether the validator should stop requiring the line waits for these measurements; it isn't changed before them.
- Without `--session 1` the summary only reports problems, and exits 0 on partial logs.
- **Record:** the summary's `boot`, `start`, `play` and `slow` figures, and `heap_min_lowest` and `stack_free_min_lowest`. See [Reading the status lines](#reading-the-status-lines) for what they mean and the thresholds.

### Stage 10: diagnostics build (optional) — **Approval:** a flash write; another to put the game back

The diagnostics build checks every key's mapping, the SD card with a write/read-back self-test, a measured content load (time, heap, stack) and the panel's edges and colours. It writes test files only under `/tandem/saves/_diag/`, and only after a key press.

1. The monitor is already quit (stage 9). Download mode and the `lsof` check ([before download mode](#before-every-download-mode-step)), then:

   ```sh
   W="$(mktemp "$EV/write-diag-$(date -u +%Y%m%dT%H%M%SZ)-XXXX")"
   python3 -I "$GATE" check --port "${PORT:?set PORT first}" --target "$EV/target.json" --deny-mac-file "$EV/deny-macs.txt" > "$EV/check-before-write-diag.json" && backup_ok && (cd "$EV" && shasum -a 256 -c SHA256SUMS) && "$ESPTOOL" --chip esp32s3 --port "${PORT:?set PORT first}" --before no-reset --after no-reset write-flash --flash-mode keep --flash-freq keep --flash-size keep 0x0 "$EV/tandem-diag-merged.bin" > "$W" 2>&1
   echo "exit $?"
   tail -n 4 "$W"
   grep -E '"flash_status"|"quad_enable"' "$EV/check-before-write-diag.json"
   ```

   **Expect:** as in stage 3. `check-before-write-diag.json` also records the status register **after the game has booted**: `quad_enable` must now be `true` [HW].

2. Unplug USB, card in, connect USB. Start the monitor without reconnecting:

   ```sh
   "$PIO" device monitor -d "$EV" -p "${PORT:?set PORT first}" -b 115200 --dtr 0 --rts 0 --no-reconnect -f time -f log2file
   ```

   Wait for the `boot` line before pressing a key: the monitor's open restarts the diagnostics build (stage 5), and a self-test it interrupted would stop mid-write [I]. Then follow the [plan's stages 2 and 3](hardware-validation-plan.md#stage-2-sd-content-load-and-frame-cardputer-diag-sd-card-in): the notice, a key, the self-test (`SD self-test 6/6 ok`), the measured load (`after load stack min free`), the test pattern (a 1-pixel white border on all four edges over dark blue), frame push times, then every key on the key screen.
3. Type `reset` and Enter: **expect** "Software reset", then the diagnostics notice again. The monitor quits when the device restarts; start it again (the block above) to see a new `boot=` id. Its open restarts the device once more, so the line probably reads `reset=usb`, not `sw` [I]. The screen's "Software reset" and the notice are the evidence of the software reset.
4. To leave the device with the game (a new approval): quit the monitor, download mode and the `lsof` check ([before download mode](#before-every-download-mode-step)), then:

   ```sh
   W="$(mktemp "$EV/write-game-again-$(date -u +%Y%m%dT%H%M%SZ)-XXXX")"
   python3 -I "$GATE" check --port "${PORT:?set PORT first}" --target "$EV/target.json" --deny-mac-file "$EV/deny-macs.txt" > "$EV/check-before-write-game-again.json" && backup_ok && (cd "$EV" && shasum -a 256 -c SHA256SUMS) && "$ESPTOOL" --chip esp32s3 --port "${PORT:?set PORT first}" --before no-reset --after no-reset write-flash --flash-mode keep --flash-freq keep --flash-size keep 0x0 "$EV/tandem-game-merged.bin" > "$W" 2>&1
   echo "exit $?"
   tail -n 4 "$W"
   ```

   **Expect:** as in stage 3. Stage 3's own records stay as they were.

### Stage 11: close the session — **Approval:** opens the serial port (reads only)

Record the status register once more after all the boots, and confirm the device is still the target. First quit the monitor, enter download mode and run the `lsof` check ([before download mode](#before-every-download-mode-step)). Then:

```sh
python3 -I "$GATE" check --port "${PORT:?set PORT first}" --target "$EV/target.json" --deny-mac-file "$EV/deny-macs.txt" > "$EV/check-close.json"
echo "exit $?"
grep -E '"flash_status"|"quad_enable"' "$EV/identify.json" "$EV/check-close.json"
```

- **Expect:** `exit 0`. `quad_enable` is `true` at the close. It was either already `true` at identify, or went from `false` to `true` once. It is never `false` after a QIO boot [HW]. Anything else is a finding for the flash-mode note.
- Then unplug USB. List the evidence with `ls -l "$EV" "$EV/logs"`.
- Make [the second copy](#the-second-copy-of-the-evidence) again: a new dated copy of the whole folder, with every log of the session. Keep the earlier copy too.

**Report** (in the issue: results only; no MAC, serial number, port name or personal path): the commit and digests, which stages passed, the figures from stage 9, the QE values from stages 1 and 11, the identified `layout` (and, if the owner accepted an unexpected one, its `layout_differences`), every failure with its photo or log line, and anything that surprised you.

## Reading the status lines

The firmware's status lines ([format](../firmware/cardputer/README.md#status-lines)) measure the **application's heap**, not the chip's memory. The two differ by a lot.

**Physical SRAM: 512 KiB on the ESP32-S3** [V ESP-IDF v5.5.5 `soc/esp32s3/include/soc/soc.h`]:

- SRAM0: 32 KiB, instruction bus only (0x40370000–0x40377FFF);
- SRAM1: 416 KiB on both buses (data address 0x3FC88000–0x3FCEFFFF);
- SRAM2: 64 KiB, data bus only (0x3FCF0000–0x3FCFFFFF).

**What comes off before the heap,** in this build [V libs' `sdkconfig.h`, `heap/port/esp32s3/memory_layout.c`, the link map]:

- instruction cache: 16 KiB of SRAM0 (`CONFIG_ESP32S3_INSTRUCTION_CACHE_16KB`); the rest of SRAM0 is instruction-only and holds the start of the IRAM code;
- data cache: 32 KiB at the top of SRAM2 (`CONFIG_ESP32S3_DATA_CACHE_32KB`);
- IRAM code: 67,072 B (code that must run with the flash cache off: interrupt handlers, the flash driver, the flash guard's stubs);
- static data and BSS: 29,196 B in the game build at `911f512` (`.dram0.data` 15,388 + `.dram0.bss` 13,808; 56 B more in the diagnostics build; size table in [embedded-platform.md](research/embedded-platform.md#sizes)).

The ROM's own data area near the top of SRAM1 is handed back to the heap once the app runs ("recycled by heap allocator in app_main task"). The 8 KiB of RTC FAST memory, outside the 512 KiB, is added to the heap (`CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP`). So **`heap_total`, the internal byte-addressable heap, is expected to be about 378 KiB** (387,016 B in the game build at `911f512`: 346,096 B from its `_heap_start`, 0x3FC9B810, to 0x3FCF0000, plus 32 KiB of SRAM2, plus the RTC FAST memory less the 40 bytes ESP-IDF keeps out of the heap at its top, `.rtc_reserved`) [I], not 512 KiB. `heap_total` is the authority [HW].

**Before the `boot` line** the heap has already paid for FreeRTOS and its task stacks (the 16 KiB loop task among them), the USB serial buffers (2 KiB transmit), M5Unified, M5GFX and the keyboard driver, and the 64,800-byte frame buffer. The SD mount (about 13 KB: a FatFs window and two file buffers of 4 KB) comes later, when the game starts. Estimate for `heap_free` at `boot`: 230–280 KB [I].

| Figure | What it says | Expect / stop |
|---|---|---|
| `heap_total` | the application's heap: all of it, used or not | about 378 KiB [I]; record it |
| `heap_free` at `boot` | what is left for the SD mount, the engine and content | record; estimate 230–280 KB [I] |
| `heap_largest` | the biggest single allocation possible now. The engine reads each file whole into one buffer (role files up to 24 KB) and the parser needs more on top | stop and report if it falls below about 40 KB during play [I] |
| `heap_min` | the lowest `heap_free` ever since boot: the peak. Peak use beyond the boot state = `heap_free` at `boot` − the lowest `heap_min` | record the summary's `heap_min_lowest`; the reviewer's estimate is about 120 KB peak while loading a 20 KB role file [I] |
| `heap_largest` far below `heap_free` | fragmentation | record; no threshold yet |
| `stack_size`, `stack_free_min` | the loop task's 16,384-byte stack, and the bytes of it never touched since boot (the high-water mark; FreeRTOS fills stacks with a pattern and scans it [V ESP-IDF]) | the static worst case leaves 2,976 B (game) and 2,496 B (diagnostics), at the nesting cap with a long float (static bounds of 13,408 and 13,888 B, computed by `stack_bound.py` from the `911f512` ELFs [V for the frames; I for the bound]; [embedded-platform.md](research/embedded-platform.md#stack)). The example content should leave far more. **Stop below 1,024 B** |
| `push_avg_us`, `push_max_us` | one frame to the panel: 64,800 bytes at 40 MHz SPI is 12.96 ms at least, plus M5GFX's byte swapping [I] | about 13,000–15,000 µs [I]; report a `push_max_us` above 20,000 µs that repeats. A push far below 13,000 µs means less than a full frame reached the panel: check `disp_w` and `disp_h` |
| `disp_w`, `disp_h` | the display's size once its rotation is set (firmware that reports it) | 240 and 135; anything else: stop, the picture is turned or clipped (the summary reports it as a problem) |
| `render_avg_us`, `render_max_us` | the engine drawing a frame into RAM | record [?]; frame time is render + push |
| `frames` | frames pushed per 10 s window. The game pushes only when the screen changes, and at most 30 per second | 0 while idle, up to 300 while text appears |
| `key_max_us`, `key_us` (`ev=slow`) | key handling time; slow lines are role loads and saves (SD writes with `fsync`) | record load and save times; a save above 1 s is a finding [I], except the first save on a freshly prepared card, which is one above 2 s (stage 7) |
| `dropped` | lines the firmware didn't send because the port had no room (by design; the game never waits for the console) | not a device fault, but lines are missing from the logs: session 1's evidence needs 0 (stage 9) |
| `flash_refused`, `formats_refused` | writes the flash guard refused | **must be 0**; anything else, stop and report |
| `boot`, `reset` | an id drawn at each boot, and why the chip reset (`esp_reset_reason`) | `poweron` or `usb` for each planned power-up, `sw` after the diagnostics' `reset` (or `usb` if a monitor's open restarted it again, stage 10 [I]); `panic`, a watchdog (`int_wdt`, `task_wdt`, `wdt`), `brownout` or `unknown` is a finding |

## Later stages (not session 1)

- **Later sessions on this device** copy this session's `target.json` into their own evidence folder (`/bin/cp`, byte for byte), set `BK` to this session's evidence folder for `backup_ok` (the original, never [its copy](#the-second-copy-of-the-evidence)), and use `check` only. `identify` refuses this device from now on, because the game's layout has a SPIFFS partition. That is by design: `identify` is for first contact.

- **Later sessions with session 1's card** gate every card step with `card_check.py volume` against stage 4's record. That record includes the reader's place in the Mac's USB tree (`DeviceTreePath`), which can change when the reader or a dock is re-plugged or the Mac's cables are moved. **If the volume check refuses only because `DeviceTreePath` differs:**
  - Stop and get the owner's go-ahead, as stage 4 does for a new record.
  - Identify the card again with stage 4, steps 1 and 2, **in the later session's own evidence folder**, never session 1's: those steps write `disks-before.plist`, `disks-after.plist` and `card-identify.json` there. A record is never edited or replaced.
  - Check the printed fields against the card in your hand. The fields the volume check compares can't tell two cards of one model in one reader apart ([`card_check.py`](../firmware/cardputer/scripts/card_check.py)'s notes), so before the new record is used, run `card_check.py volume` with it as `--target` and session 1's `card-manifest-before.json` as `--manifest`: the card's sentinel must match. A clone of the card would match too.
  - Name the new record in the next card-write approval.
  - Any other difference: stop. [V: a later session, 2026-12-20: the same card, reader and port, after the Mac was moved; only `DeviceTreePath` differed.]

- Keyboard soak, power (battery only, USB unplugged during play, low battery, a key held at start): [plan stages 3 and 5b](hardware-validation-plan.md#stages).
- With the Cap fitted, antenna first (plan stage 6), and as a Launcher guest beside MeshCore (plan stage 7, cardputer-lab's procedure and gates).
- **SD preservation beside Launcher and other guests** needs a wider baseline than session 1's. Before any Launcher or guest step, record the whole card with `card_manifest.py create` (Launcher's files, every guest's files and data, Tandem's), and compare after each step. Then `/tandem/saves` is no longer the only expected change: Launcher and the other guests write their own files, so every `CHANGED:`, `ADDED:` and `REMOVED:` line needs a decision about which guest made it and whether it may. That stage defines its own expected changes; the script knows only session 1's. A file manifest also sees one mounted volume: if Launcher or a guest uses another partition on the card, or raw sectors, that needs its own evidence.
- **Order** (owner decision, 2026-12-11):
  - Session 1 runs the game first, for a baseline.
  - The diagnostics build (stage 10) is evaluated and approved only after that baseline.
  - Physical measurements come before more theoretical resource analysis: heap, the largest free block, minimum heap, stack high-water marks, keyboard responsiveness, display timing, and save and load observations.
- **Separately approved follow-ups, never part of session 1:**
  - deliberate power interruption;
  - storage fault injection;
  - powered card insertion or removal, including the retry path and the later #1 stage below;
  - save durability under power loss over many runs (plan stage 8);
  - any other consequential durability experiment.
- **Audio** (placeholder, if audio lands): its validation steps go here. At least the heap and stack cost (I²S DMA buffers, any audio task's stack), CPU time against frame timing, behaviour at boot (no pop, nothing loud), volume and mute, and that the ES8311 codec at I²C 0x18 doesn't disturb the keyboard on the same bus.

## Later sessions: bounded approval and checkpoints

The owner's decision of 2026-12-19, restated on 2026-12-20, for sessions after session 1.

**Approvals:**
- **No approval needed:** host-side builds, tests, fixture staging, digests and evidence analysis.
- **One approval per bounded session:** ordinary non-destructive testing on the designated test device and its identified card. The approval names the device, the card, the session's checkpoints, and when it ends: when those checkpoints are done, or on a date it names. It covers:
  - connecting the device to run the game, and the serial capture (each open restarts the game, stage 5). Not download mode or any esptool call, unless the approval names them;
  - key presses, and the saves the game writes as it is played;
  - USB power cycles and monitor restarts, **at a rest point only**: the library, the title or the role list, with no save under way. A reset during a save is deliberate power interruption, a separate stage (above);
  - moving the card between the **unpowered** device and the Mac;
  - card checks that only read: `card_check.py`, `card_manifest.py`, listing files. macOS writes its own metadata when it mounts a card (`.fseventsd`, `.Spotlight-V100`, `.Trashes`; stage 8). That is part of mounting, not a card write.
- **Approved individually, just before each:**
  - every flash write;
  - every card write: any file the Mac writes, copies, changes or deletes on the card on the operator's command, including adding content;
  - a card erase or format;
  - a partition change;
  - powered card insertion or removal, which is its own later stage (above);
  - anything destructive or consequential;
  - any other device.
- **A stop ends the approval.** Any of this runbook's stop conditions ends the bounded session: for example a crash or watchdog reset, `flash_refused` or `formats_refused` above 0, a gate's refusal, a low stack, the wrong display or firmware. Keep the failing run and its logs, report, and wait for a new approval.
- **Unchanged:** the automated gates stay in every chain. That's `check`, `backup_ok` and the digests before a write, and `card_check.py` and `card_manifest.py` around card steps. So do all of the [session-wide rules](#the-target-and-its-exception): the lab device unplugged and on the deny list, one Cardputer at a time, the side switch off, power fully off before a card or cable is moved, the Cap and any radio off, and the identity and flash-image rules.

**Checkpoints:**
- Split a session into checkpoints that are useful on their own. A short window then ends at a checkpoint, and the next window resumes at the first one not done. A checkpoint that ended incomplete without a fault (lines lost, the window ran out) may be run again: the new run replaces it in the analysis, and the earlier logs are kept. A checkpoint that hit a stop is never re-run to replace it (above).
- **A fresh boot for each measurement that needs one.** `heap_min` is the boot's low-water mark, so a role load's peak (`heap_free` before the key − `heap_min` after it) is valid only when that load lowered `heap_min`. Give each role's first measured load its own boot. A monitor start or reconnect restarts the game, which gives a fresh boot without a power cycle.
- **Read the state just before each key.** Any bytes from the host give one `ask` line (the firmware reads all that are waiting), so a capture that sends a byte every half second records the role list's `heap_free` and `heap_largest` just before each load, without anyone pressing Enter. No such capture tool is in the repository yet.
- **No routine erase:** reuse the identified card and add content to it. A fresh filesystem is needed only to reproduce the first-save pause ([stage 7](#stage-7-keyboard)), with its own approval.
- **Serial evidence instead of photos where it is enough:** `disp_w`/`disp_h`, `fw=`, load and save times, heap and stack. A photo or a look is still needed for what the lines can't show, such as upright versus upside down, or whether a resume landed on the right scene.

## Later stage: error recovery with Enter (#1)

Not one of session 1's stages above. Run it in a later, separately approved session (it handles the card while the device runs), with a build that includes #1: Enter on the engine's error screen then tries again. With the library (#2), the footer is `Enter: try again  Esc: menu  ;/.`. Expectations, failure signs and recovery are in [plan stage 5c](hardware-validation-plan.md#stage-5c-error-recovery-with-enter-cardputer-1).

**Approval:** this stage writes the card on the Mac (it breaks a content file and restores it) and runs the device. It also pulls and reinserts the card **while the device runs, on purpose**: the one exception to "cables and card only with USB unplugged". That makes it a powered-card experiment, which needs its own explicit approval (owner decision, 2026-12-11).

**Powered-off variant (2026-12-12; [plan stage 5c](hardware-validation-plan.md#stage-5c-error-recovery-with-enter-cardputer-1), two parts):** most of what #1 needs can be shown without moving the card while the device runs. Steps 1 and 2 up to "Still failing after 1 retry.", then unplug USB instead of pulling the card; step 3's fix on the Mac; card in, connect USB, choose the adventure and the role: it resumes at its saved scene, with its items; unplug USB; step 4. That shows the error screen, Enter on content that still fails, that a failed load writes no save, and the resume after the fix. Pulling the card in step 2, putting it back into the running device in step 3 (the remount picked up by Enter), and step 5 stay in the powered-card experiment.

1. Play a few actions in one role. Unplug USB and put the card into the Mac. Record the saves, then break the content:

   ```sh
   CARD=/Volumes/TANDEM
   shasum -a 256 "$CARD"/tandem/saves/example/slot*/*.sav > "$EV/saves-before-break.sha256"
   cat "$EV/saves-before-break.sha256"
   card_ok && /usr/bin/sed -i '' 's/^format = 1$/format = 2/' "$CARD/tandem/adventures/example/adventure.toml"
   grep -n '^format' "$CARD/tandem/adventures/example/adventure.toml"
   diskutil eject "$CARD"
   ```

   **Expect:** at least one digest per slot file, and `5:format = 2`. `/usr/bin/sed` is macOS's own: GNU sed's `-i` takes its argument differently.

2. Card into the device, connect USB, start the monitor (stage 5). With the library, the adventure is listed as "example (can't be loaded)": choose it. **Expect** the engine's error screen naming `adventure.toml` and `format`. Press Enter: **expect** "Still failing after 1 retry." Pull the card and press Enter: **expect** "Can't reach the adventure's files: the card or folder that holds them isn't available."

3. Fix the file on the Mac:

   ```sh
   CARD=/Volumes/TANDEM
   card_ok && /bin/cp -X "$REPO/content/example/adventure.toml" "$CARD/tandem/adventures/example/adventure.toml"
   diff "$REPO/content/example/adventure.toml" "$CARD/tandem/adventures/example/adventure.toml" && echo FIXED
   diskutil eject "$CARD"
   ```

   Put the card back into the running device and press Enter. **Expect** the role selection; choose the role you played: it resumes at its saved scene, with its items. Don't act: unplug USB.

4. Back on the Mac, the saves must be exactly as before:

   ```sh
   CARD=/Volumes/TANDEM
   shasum -a 256 -c "$EV/saves-before-break.sha256"
   diskutil eject "$CARD"
   ```

   **Expect** `OK` for every file. A changed digest means the retry wrote a save: stop and report.

5. A card pulled mid-game: card in, connect USB, continue the role. Pull the card and make a state change. **Expect** "Saving failed! Progress may be lost." Put the card back and make another state change. **Expect** no "Saving failed" this time.

6. Quit the monitor and summarise the logs as in stage 9, but without `--session 1` (that verdict is session 1's). Each Enter gives an `ev=slow` line: `key_us` is the remount plus the reload. Record them.

## Later stage: the adventure library (#2)

Also not one of session 1's stages. With a build that includes #2, the game opens on a library of every adventure in `/tandem/adventures`. Session 1's single example is a one-entry library: choose it (`1` or Enter) to reach the role selection that stage 6 expects. Expectations, failure signs and the scan measurements are in [plan stage 5d](hardware-validation-plan.md#stage-5d-the-adventure-library-cardputer-2).

**Approval:** this stage writes the card on the Mac (it adds three folders and later removes one) and runs the device.

1. Unplug USB and put the card into the Mac. Add adventure B, a copy of A with the same `id`, and a folder whose `adventure.toml` doesn't load:

   ```sh
   CARD=/Volumes/TANDEM
   A="$CARD/tandem/adventures"
   card_ok &&
     /bin/cp -R -X "$REPO/content/example" "$A/second" &&
     /usr/bin/sed -i '' -e 's/^id = "example"$/id = "second"/' -e 's/^title = "The Two Keys"$/title = "The Second Copy"/' "$A/second/adventure.toml" &&
     /bin/cp -R -X "$REPO/content/example" "$A/third" &&
     mkdir "$A/zbroken" &&
     printf 'format = 1\nid =\n' > "$A/zbroken/adventure.toml" &&
     dot_clean -m "$CARD/tandem"
   grep -H -E '^(id|title) ' "$A"/*/adventure.toml
   diskutil eject "$CARD"
   ```

   **Expect:** `example` and `third` with `id = "example"` and `title = "The Two Keys"`; `second` with `id = "second"` and `title = "The Second Copy"`. Each is followed by its roles' `id` lines (`archivist`, `gardener`). `zbroken` shows `id =` with no value.

2. Card into the device, connect USB, start the monitor. Check the library against plan stage 5d, step 1. Choose each dimmed entry once, then Escape → Choose another adventure.

3. To play A, take the copy off the card on the Mac:

   ```sh
   CARD=/Volumes/TANDEM
   card_ok && rm -rf "$CARD/tandem/adventures/third"
   ls -A "$CARD/tandem/adventures"
   diskutil eject "$CARD"
   ```

   **Expect:** `example`, `second` and `zbroken` (plus any `._*` file macOS may have left; the game skips hidden names).

4. Play A and B, switch between them and power cycle as in plan stage 5d, steps 3 to 5.

5. On the Mac, only the two adventures have saves:

   ```sh
   CARD=/Volumes/TANDEM
   ls -A "$CARD/tandem/saves"
   find "$CARD/tandem/saves" -type f -exec ls -l {} + > "$EV/library-saves.txt"
   cat "$EV/library-saves.txt"
   diskutil eject "$CARD"
   ```

   **Expect:** `example` and `second` (and `_diag` if the diagnostics build ran), each with `slot0/` and `slot1/` files for the roles played.

6. Restore the card for other stages: remove `second` and `zbroken` the same way, or prepare it again from stage 4 with new names for its records (for example `card-target-2.json` and `card-manifest-before-2.json`): a record or manifest is never replaced. The stage 8 comparison only holds against a manifest taken after the last change made on the Mac.

## Later stage: both reference adventures (D6)

Not one of session 1's stages: run it after session 1's baseline, in a later session with its own approval, with the game build. It is [plan stage 5e](hardware-validation-plan.md#stage-5e-both-reference-adventures-both-roles-cardputer-after-session-1s-baseline): both adventures, both roles, literal and derived answers, library return and resume, and a restart that must touch only its own role. Every card change is on the Mac with the device off (USB unplugged, switch off); no powered card handling.

**Approval:** this stage writes the card on the Mac (it adds The Dark Lighthouse) and runs the device.

In a new session's evidence folder, first copy session 1's `target.json`, `card-target.json` and `card-manifest-before.json` into it with `/bin/cp` (`card_ok` reads the last two; if stage 4 was redone under other names, copy those and set `CARD_TARGET` and `CARD_MANIFEST`), and set `BK` to session 1's evidence folder (no flash write is planned here, but the recovery path's writes check the backup).

1. Card into the Mac. Add the second adventure and record the card:

   ```sh
   CARD=/Volumes/TANDEM
   card_ok &&
     /bin/cp -R -X "$REPO/content/lighthouse" "${CARD:?set CARD first}/tandem/adventures/" &&
     dot_clean -m "${CARD:?set CARD first}/tandem" &&
     diff -r "$REPO/content/lighthouse" "${CARD:?set CARD first}/tandem/adventures/lighthouse" && echo CONTENT-OK &&
     python3 -I "$FW/scripts/card_manifest.py" create --card "${CARD:?set CARD first}" --out "$EV/card-manifest-5e.json" > "$EV/card-manifest-5e-create.json"
   echo "exit $?"
   ls -A "${CARD:?set CARD first}/tandem/adventures"
   diskutil eject "${CARD:?set CARD first}"
   ```

   **Expect:** `card_check: volume: OK`, `CONTENT-OK`, `exit 0`, and `example` and `lighthouse` (plus any `._*` file macOS left; the game skips hidden names). **Stop on** a `REFUSED:` line or another exit: nothing after the failure ran.

2. Card into the device, connect USB, start the monitor (stage 5). Follow plan stage 5e, steps 1 to 4.

3. Before the restart (plan stage 5e, step 5): unplug USB, card into the Mac, record every save file:

   ```sh
   CARD=/Volumes/TANDEM
   find "${CARD:?set CARD first}/tandem/saves" -type f -name '*.sav' -exec shasum -a 256 {} + > "$EV/saves-before-restart.sha256"
   cat "$EV/saves-before-restart.sha256"
   diskutil eject "${CARD:?set CARD first}"
   ```

   **Expect:** a `slot0` line for each role played, and a `slot1` line for each role that has saved more than once (the slots alternate, ADR-0004), under `example/` and `lighthouse/`.

4. Card into the device, connect USB. Restart one Dark Lighthouse role (Menu → Restart this role, Enter), take one action, unplug USB. Card into the Mac:

   ```sh
   CARD=/Volumes/TANDEM
   shasum -a 256 -c "$EV/saves-before-restart.sha256"
   python3 -I "$FW/scripts/card_manifest.py" compare --card "${CARD:?set CARD first}" --before "$EV/card-manifest-5e.json" > "$EV/card-manifest-5e-compare.json"
   echo "exit $?"
   diskutil eject "${CARD:?set CARD first}"
   ```

   **Expect:** `FAILED` only for the restarted role's `lighthouse/slot*/<role>.sav` files recorded in step 3 (one or two of them), and `OK` for every other save file (`shasum` then warns that one or two checksums did not match: that is the expected result here). A restarted role that had only `slot0` also gains a `slot1`, which this list doesn't cover; the manifest comparison lists it under `/tandem/saves`. Then `card_manifest: compare: OK` and `exit 0`. **Failure:** any other save file `FAILED`, or a `CHANGED:`, `ADDED:` or `REMOVED:` line outside `/tandem/saves`: stop and report.

5. Card into the device, connect USB: the restarted role starts over, the others resume. Quit the monitor and summarise the logs as in stage 9, without `--session 1`.

## Sources

Read 2026-12-10.

- M5Stack docs: [Cardputer-Adv](https://docs.m5stack.com/en/core/Cardputer-Adv) (download mode) and the [factory restore guide](https://docs.m5stack.com/en/guide/restore_factory/cardputer_adv).
- [m5stack/M5Cardputer-UserDemo](https://github.com/m5stack/M5Cardputer-UserDemo) releases `ADV-V0.2` and `ADV-V0.3` (digests from the GitHub API); source at `ADV-V0.3`: `partitions.csv`, `sdkconfig.defaults`, `main/main.cpp`, `main/hal/hal.cpp`, `main/hal/utils/settings/settings.cc`.
- esptool v5.4.0 (tag object `f3272c0`, the pinned `tool-esptool 2.50400.0`): `esptool/__init__.py`, `cmds.py`, `loader.py`.
- ESP-IDF partition table format and rules: v5.5.5 (`b774170`) and v5.4.2 (`f5c3654`, the factory demo's IDF per its app description), `components/partition_table/gen_esp32part.py` (`from_binary`, `to_binary`, `verify`, `ALIGNMENT`), `components/bootloader_support/src/flash_partitions.c` (`esp_partition_table_verify`), `include/esp_flash_partitions.h`; [partition tables guide](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/partition-tables.html) (v5.5: app offsets 64 KiB aligned, app sizes 4 KiB, 0xC00 bytes of table, the MD5 entry).
- The factory layout: `m5stack/M5Cardputer-UserDemo` `partitions.csv` (SHA-256 `dab03132…5cb2`, identical at `ADV-V0.2`, `ADV-V0.3` `452db44` and branch `CardputerADV` `9d71903`, last changed in `f0a0d5b`); bytes 0x8000–0x8FFF of the `ADV-V0.3` release image (SHA-256 `45243667…7e5f`).
- ESP-IDF v5.5.5: `components/soc/esp32s3/include/soc/soc.h`, `components/heap/port/esp32s3/memory_layout.c`; v5.5 guides: [USB-Serial/JTAG console](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/usb-serial-jtag-console.html), [memory types](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/memory-types.html), [heap allocation](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/system/mem_alloc.html), [RF calibration](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/RF_calibration.html).
- Arduino-ESP32 3.3.12 `cores/esp32/HWCDC.cpp`; `framework-arduinoespressif32-esp32s3-libs 3.3.12` `qio_qspi/include/sdkconfig.h` and `bin/bootloader_qio_80m.elf`; `platform-espressif32` 8.0.0 `builder/main.py`; PlatformIO 6.2.0 `device/monitor`.
- cardputer-lab (read only): `docs/hardware/cardputer-adv-cap-lora-1262.md`, `docs/guides/meshcore-identity-backup.md`, `tools/recovery/recovery.sh`, `research/firmware-catalog/` (UserDemo image layout), `docs/research/flash-endurance.md` (PHY calibration storage).

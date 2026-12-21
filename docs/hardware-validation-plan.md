# Hardware validation plan: Cardputer ADV firmware

A first plan for the owner to check the firmware on a real Cardputer ADV. Writing firmware to a device, opening a serial port and pulling power during a write are owner actions, and each stage needs the owner's approval when it is run. An approval covers one stage, or one bounded session of non-destructive checkpoints that the approval lists (owner decision, 2026-12-19). Flash writes, card writes, erases, partition changes, powered card handling and any other device are still approved one at a time, and a stop ends a session's approval ([runbook](hardware-session-1.md#later-sessions-bounded-approval-and-checkpoints)). An approval never carries over to a retry after a stop, a rollback or the next stage.

Status: firmware built and checked automatically (see [docs/research/embedded-platform.md](research/embedded-platform.md)). Hardware session 1 ([#5](https://github.com/skwid138/tandem/issues/5)) ran on 2026-12-18 and 19; its corrections to the runbook are tracked in [#27](https://github.com/skwid138/tandem/issues/27). **Hardware-validated so far:** the display's orientation, size and frame push time ([#25](https://github.com/skwid138/tandem/issues/25), 2026-12-20). No other stage of this plan is recorded as hardware-validated yet. Session 1's results are kept privately.

**The first session** ([#5](https://github.com/skwid138/tandem/issues/5)) has its own step-by-step runbook: [docs/hardware-session-1.md](hardware-session-1.md). It covers the recovery path, factory-only data, wrong-device protection, exact commands, evidence and stop points for the game alone on a new Cardputer ADV, and refers back here for each stage's expectations.

## Which device

- **Do not use the lab's existing Cardputer ADV for game testing** while it holds the MeshCore identity, unless the lab's backup procedure has been followed first: a verified full-flash backup and identity check as described in cardputer-lab's [`docs/guides/meshcore-identity-backup.md`](https://github.com/skwid138/cardputer-lab/blob/main/docs/guides/meshcore-identity-backup.md) (L1 full flash image, L2 verification), stored where the lab keeps private backups. A lost identity cannot be recreated.
- **Preferred:** a second, disposable Cardputer ADV for stages 1–5 (standalone). The game firmware is built to write nothing to the flash, but installing any firmware is itself a flash write. Session 1 uses a new, unprovisioned ADV (no identity, no personal data). Before its first flash write, a verified full 8 MiB factory backup is a prerequisite (owner decision, 2026-12-12; it superseded the earlier waiver for this device), and every write checks it ([runbook](hardware-session-1.md#the-target-and-its-exception)).
- **Under Launcher** (stage 7) the install is done by Launcher on the lab's device, following the lab's own slot plan and gates. This repository supplies the image, its SHA-256 and its check report; deploying it is cardputer-lab's work.

## Preconditions (every stage)

1. A build at a recorded commit, from a clean tree (version without `.dirty`), whose `image-check.json` lists no failures. Record the commit, the environment and `firmware.bin`'s SHA-256.
2. A test microSD card, FAT32, holding no personal data. Copy `content/example/` to `/tandem/adventures/example/` on it. (exFAT cards will not mount; that is expected.)
3. The Cap LoRa-1262: stages 1–5 **without** the Cap. For stage 6 with the Cap fitted, follow the lab's rules: **antenna attached before power-on**, no hot-swapping the Cap. The game never uses the radio; the antenna rule protects the hardware anyway.
4. **Power fully off before connecting or disconnecting anything, a card included:** USB unplugged and the side switch off (owner decision, 2026-12-11). With USB power the side switch alone doesn't switch the device off. No powered card insertion or removal unless a stage is approved as a powered-card experiment.
5. Evidence to keep: the serial log (if the owner opens one), photos of the screen with only the example content visible, timings, and any failure messages. No personal material.

## How the firmware would be written (owner only, with approval)

- **Standalone, disposable device:** the owner builds, then writes with PlatformIO (`pio run -e <env> -t upload`) or writes a merged image with esptool. Either writes the bootloader, partition table, `boot_app0.bin` and the app. Session 1 uses the merged image, made with the image headers kept as built (the same bytes PlatformIO's upload writes), behind the wrong-device gate ([runbook](hardware-session-1.md), stages 2 and 3). If download mode is needed: side switch off, hold G0, connect USB-C, release G0 (cardputer-lab hardware reference).
- **Under Launcher:** only `firmware.bin`, through Launcher, per the lab's procedure (stage 7).
- **Recovery** for a standalone device: rewrite its previous firmware (the lab's device: only its own backup image, by the lab's procedure) in download mode. The firmware never disables USB, JTAG or download mode and burns no eFuses. For session 1's device: [the runbook's recovery path](hardware-session-1.md#recovery-path), including M5Stack's published factory images.
- **Recovery from a crash loop** (bad content that crashes the game): after a crash, watchdog or brownout reset the game shows "The game restarted ... Press any key to continue" and loads nothing until a key is pressed. If it crashes again: switch off, take the SD card out, check or replace the adventure files on a computer (from `content/example/`), and try again. Without a card the game only shows "No SD card".

## Flash mode note

The image header says DIO (PlatformIO writes `dio` for a `qio` board), and the precompiled libraries run the flash in QIO (`CONFIG_ESPTOOLPY_FLASHMODE_QIO`). At boot, ESP-IDF's `esp_flash_init_main` calls the chip driver's `set_io_mode`; in QIO mode it reads the flash status register and, only if the Quad Enable bit is clear, writes it once with QE set. It never clears QE (ESP-IDF v5.5.5 `spi_flash_chip_generic.c`, `force_check = false`). This is a write to the flash's non-volatile status register that the firmware's guards cannot block, because it happens before the app runs.

- **Under Launcher (stage 7): answered from source and release binaries** (read-only, no device). M5Launcher 3.0.0's bootloader and app run QIO: its bootloader is byte-identical to its framework's `bootloader_qio_80m` (ESP-IDF v5.5.4). zbruceli MeshCore v0.5.0, and builds of it for the `m5stack-stamps3` board, link Arduino-ESP32 2.0.17's `qio_qspi` libraries. So Launcher's bootloader sets QE before the game starts, and the game's check writes nothing. Nothing in ESP-IDF clears QE again, so the builds can't keep flipping it [V source, coordinator's flash-mode research 2026-12-10].
- **Standalone (the merged image, stages 1–5):** the game's own bootloader is the framework's `bootloader_qio_80m.elf` in a DIO image header (PlatformIO's `_get_board_flash_mode` writes `dio` for a `qio` board; the ELF links `bootloader_enable_qio_mode`), so it sets QE once if it is clear [V build, I behaviour].
- **Still [HW]:** a read-only status-register read before the first write and after the first boot (and again around the Launcher stage), each with the owner's approval. On the ADV's GigaDevice-class flash (JEDEC manufacturer `c8`), QE is bit 9 of `esptool read-flash-status --bytes 2`. It must be set, or go from clear to set exactly once, and never clear afterwards. The first session records it: [docs/hardware-session-1.md](hardware-session-1.md).

## Stages

Each stage lists what to do, what should happen, what counts as a failure, and how to recover. **"Switch off" and "switch on" below mean power fully off and on** (precondition 4): with USB power, as in session 1, that is unplugging and connecting USB with the side switch off.

### Stage 0: legends (no power needed)

- **Do:** compare the printed key legends with the table in [docs/keyboard.md](keyboard.md#layout): which keys carry arrows, "esc", "del", "fn", "aa"/shift, "ctrl", "opt", "alt".
- **Expect:** the arrows on `;` `,` `.` `/`, Esc on `` ` ``, Del on Backspace.
- **Failure:** any difference. Record it; the key translation may need a change.

### Stage 1: boot and screen (`cardputer-diag`, no SD card)

- **Do:** write `cardputer-diag`, remove the SD card, switch on. Optionally open the USB serial console (115200). The diagnostics build first shows "Diagnostics: writes test files to the SD card ... Press any key to start"; press a key.
- **Expect:** a "No SD card" screen in a 6 × 8 font, readable, right way up, the version line at the bottom matching the build. Serial: `[tandem] tandem-adventure 0.1.0+g...` and a status line `[tandem] status v=1 ev=boot ...` with `flash_refused=0` and `formats_refused=0` (format: [firmware/cardputer/README.md](../firmware/cardputer/README.md#status-lines); opening the console restarts the device, so the `boot` line follows it [V: the game build, hardware session 1; [I] for this build]; if it's still missing, press Enter in the console to get it again). It is sampled after the frame is allocated: **record its `heap_total`, `heap_free` and `heap_largest`**, the figures the engine's content-size limits depend on (estimate 230–280 KB free).
- **Failure:** repeated boot banners (reboot loop), a blank or white screen, wrong orientation (on firmware that reports it, `disp_w`/`disp_h` other than 240/135), `flash_refused` above 0.
- **Recovery:** switch off; reflash the previous firmware in download mode.

### Stage 2: SD, content load and frame (`cardputer-diag`, SD card in)

- **Do:** switch off, insert the card (with only `content/example/` copied to `/tandem/adventures/example/`; no `saves` folder), switch on. (Inserting it while the device runs and pressing Enter, which retries the mount, is a powered insertion: a separately approved experiment.)
- **Expect:** a test pattern: dark blue with a 1-pixel white border exactly on all four screen edges. Serial:
  - `SD self-test 6/6 ok` with write and read times (files under `/tandem/saves/_diag/`, which the firmware creates);
  - a `library ...` line: the library scan's time, heap kept and heap peak, then `screen library`;
  - `roles ...` and `archivist ...` lines for the first adventure listed: load time, heap kept by the loaded game, heap peak;
  - `screen scene` (the archivist's first scene loaded), `after load stack min free ... B`;
  - `frame push avg ... us`.
- **Record:** the load's heap peak and the stack's minimum free bytes. In the diagnostics build the static worst-case bound is 13,888 B of the 16 KB stack, so expect at least about 2.4 KB free (the game build's bound is 13,408 B; both computed by `stack_bound.py` from the `911f512` ELFs, 2026-12-14, as at the closeout's `6bf87de`) [V for the frames; I for the bound]. The example content needs far less than the bound.
- **Failure:** border missing on an edge or off by a few pixels (panel offsets), wrong colours (byte order), self-test below 6/6, `screen error`, a reboot during the load, less than 1 KB of stack left, frame push far above about 13 ms, or far below it (less than a full frame reached the panel: check `disp_w` and `disp_h`).
- **Recovery:** none needed on the device; the card can be reformatted on a computer.

### Stage 3: keyboard (`cardputer-diag`)

- **Do:** press keys and watch the diagnostics screen (and serial): every letter, digit and symbol, with and without Shift; Enter, Backspace, Tab, Space; bare `` ` `` `;` `.` `,` `/`; Fn + `;` `.` `,` `/`; Fn + `` ` ``; hold an arrow and Backspace; Ctrl, Alt and Opt chords; type fast.
- **Expect:** each key shows the event in docs/keyboard.md's mapping table: bare `` ` `` `;` `.` `,` `/` as characters, Fn + them as Escape and arrows. A held arrow or Backspace starts repeating after about half a second, then about 14 per second. Ctrl/Alt/Opt chords, Fn + letters, Fn + Backspace and Fn + digits show nothing. No missed or doubled keys when typing quickly.
- **Soak (several minutes):** type as fast as possible, mash several keys at once, roll Fn and Shift chords, hold arrows and let go mid-repeat. Then check that nothing is left "held": a plain letter types lower case and no repeat runs. The screen's `kbd overflows` and `resets` counters say whether the reader had to recover; `kbd overflows`, like the serial line `[tandem] keyboard FIFO overflowed; all keys released`, also counts full batches of ten events in which nothing was lost (docs/keyboard.md, Overflow), so a nonzero count alone doesn't prove events were lost. A lower-case letter typed while Shift is still held, just after `kbd overflows` went up, is that documented cost: record it, don't count it as a failure. The reader runs with whatever chip configuration (CFG) it finds: a soak after power-on covers CFG = 0 only, and the configuration Launcher leaves (docs/keyboard.md, Overflow) would need a soak after a start from Launcher, which no stage includes yet [HW].
- **Failure:** wrong characters, missed keys, stuck repeats, a Shift or Fn that stays on, the screen no longer reacting to keys, phantom keys during three-key chords (record which), repeat timing that feels wrong.

### Stage 4: stack and size limits (`cardputer-diag`, then `cardputer`; test card only)

Edit files **on the test card only**, never in the repository:

- **Stack at the nesting cap:** replace `/tandem/adventures/example/archivist.toml` on the card with exactly these two lines:

  ```toml
  k1 = [[[[[1.0000000000000000000000000000000000000000000000000000001e-300]]]]]
  k2 = [[[[[[0]]]]]]
  ```

  `k1` nests to the cap with a long float (the deepest parse path); `k2` goes one level past it. With `cardputer-diag`: **expect** `screen error` naming the nesting depth, no reboot, and `after load stack min free` of at least about 2.4 KB (the diagnostics build's static bound, 13,888 B, leaves 2,496 B). Record the figure.
- **Size limits:** pad `adventure.toml` with comment lines past 8,192 bytes, and separately a role file past 24,576 bytes. With `cardputer`: **expect** the oversized `adventure.toml` to make the library list the adventure as "(can't be loaded)". Choosing it, or the role with the oversized file, shows the engine's error screen naming the file and the limit, with the footer `Enter: try again  Esc: menu  ;/.`. No reboot.
- **Missing content:** remove `adventure.toml`: **expect** the library entry "example (can't be loaded)". Remove the whole `example` folder: "No adventures: the content folder holds no adventure folders." Remove `/tandem/adventures`: "The content folder is missing." Enter lists again in each case. Remove the card: "No SD card"; Enter tries again.
- **Restore** the card from `content/example/` afterwards.
- **Note:** after a content error, Enter on the error screen tries again: the firmware remounts the card, then the engine reads it again. A file fixed on a computer needs no restart (stage 5c).

### Stage 5: play (`cardputer`)

- **Do:** write `cardputer`, switch on with the example on the card. **Expect** the library with one entry, "The Two Keys"; choose it (`1` or Enter). Choose a role (`1`, `2`, or `;` `.` and Enter). Play a few actions, a prompt and the inventory (`i`). At a prompt, **expect** the footer `Enter: try it  Empty Enter: back`: Enter on an empty answer goes back to the actions without trying anything, and Fn + `` ` `` (Escape) does the same; the bare `` ` `` types a backtick there.
- **In-game menu:** from a scene press bare `` ` `` (or Fn + `` ` ``). **Expect** a menu with Continue, Restart this role, Choose another role and Choose another adventure (in that order, numbered 1 to 4). If the scene's text is still appearing, the first Escape only completes it, like any key; the next one opens the menu.
  - **Restart:** choose it; **expect** "Enter: start over  Esc: keep playing"; Enter starts the role over, Escape keeps the progress.
  - **Choose another role:** **expect** the role selection; the other role starts from its own save or fresh.
- **Saves:** switch off mid-role and on again; **expect** the role to resume where it was. On a computer, the card holds `/tandem/saves/example/slot0/<role>.sav` and `slot1/`, created by the firmware on a card that had only the content.
- **Card pulled mid-game:** pull the card, take an action that saves, put the card back, take another action. **Expect** "Saving failed! Progress may be lost." in the footer while the card is out, and no crash or reboot. With the card back, the next action saves again: the firmware remounts the card once before that save [HW] (stage 5c checks it in detail).
- **Failure:** keys that do nothing, the menu not opening without Fn, a restart that doesn't take after a power cycle, "Saving failed! Progress may be lost." with the card in, any file written outside `/tandem/`.

### Stage 5b: power (`cardputer`)

- **Battery only:** play for 30 minutes on battery with USB unplugged. **Expect** no difference from USB power; record the battery drop if the owner has a way to.
- **USB unplugged during play:** with USB connected, unplug it mid-game. **Expect** the game to keep running (a reboot on USB disconnect has been reported for other firmware on this board [S, cardputer-lab]).
- **Low battery:** play until the battery is nearly flat. **Expect** either normal play or, after a brownout reset, "The game restarted after low power (brownout). Press any key to continue", never a reboot loop. Charge, then press a key.
- **Key held at start:** start the game (from Launcher in stage 7, or by switching on) while holding Enter, and separately while releasing it during the start. **Expect** the keyboard to work normally afterwards: no stuck key, no dead keyboard.

### Stage 5c: error recovery with Enter (`cardputer`, #1)

The engine's error screen tries again on Enter, after the firmware remounts the card (firmware README, "SD card"). Needs a build that includes #1. The exact commands are in [docs/hardware-session-1.md](hardware-session-1.md#later-stage-error-recovery-with-enter-1).

**Two parts (2026-12-12).** The owner ruled out powered card handling for the first session (2026-12-11), and it stays a separately approved experiment. Most of this stage doesn't need it:

- **Powered off, card moved only with USB unplugged and the switch off:** the broken-file steps 1 to 6, then switch off instead of pulling the card; fix the file on the computer; card in, switch on, choose the adventure and the role. **Expect** the role to resume at its saved scene, and the save files' SHA-256 values unchanged (step 9). That covers the error screen, Enter on content that still fails, a failed load writing no save, and resuming after the fix. It can run with the first stages after the baseline, with its own approval.
- **Deferred, needs powered card handling and its own approval:** step 7 (the card pulled, then Enter), step 8 (the fix picked up by Enter without a restart: the remount), and everything under "a card pulled mid-game" below.

- **Do, a broken file:**
  1. Play a few actions in a role, then switch off.
  2. On a computer, record the SHA-256 of `/tandem/saves/example/slot*/<role>.sav`.
  3. Break the content: set `format = 2` in `adventure.toml`, or break a line of the role's file.
  4. Card in, switch on. With the library (#2) the broken adventure is listed as "(can't be loaded)": choose it.
  5. **Expect** the engine's error screen naming the file (and the line), with the footer `Enter: try again  Esc: menu  ;/.` (`Fix it, then Enter: try again  ;/.` in a build without the library).
  6. Press Enter without fixing anything. **Expect** "Still failing after 1 retry."
  7. Pull the card and press Enter. **Expect** "Can't reach the adventure's files: the card or folder that holds them isn't available."
  8. Fix the file on the computer, put the card back, press Enter. **Expect** the adventure's role selection. Choose the role: it resumes at its saved scene, with its items.
  9. Switch off without acting, and check on the computer that the save files' SHA-256 values are unchanged.
- **Do, a card pulled mid-game:**
  1. Pull the card and make a state change. **Expect** "Saving failed! Progress may be lost."
  2. Put the card back and make another state change. **Expect** no "Saving failed": one refresh, then a successful save. On the computer, the role's newer slot holds the latest state.
  3. Optional, with a second card that holds the same adventure's content and saves of the same role. First, on the computer, record the SHA-256 of that card's `/tandem/saves/example/slot*/<role>.sav`. Then pull the first card, make a state change, put the *second* card in, and make another. **Expect** "Saving failed! Progress may be lost." (here that is the expected result, not a failure), and on Choose another role (or adventure) "Your latest progress isn't saved: this role's save files are no longer the ones this game loaded or saved. Leave without it?". On the computer, the second card's save files keep the hashes recorded before. Choosing the role again loads what that card holds.
- **Saves that can't be read:** if the engine ever shows "Save file ... can't be read", its footer is `Enter: try again  Esc: menu  ;/.`, and Escape opens the menu: Back, then Use the save that can still be read if the other save file can be read, then Restart this role, and in a build with the library, Choose another adventure (4.). There is no reliable way to cause it on purpose: record it, and which file it names, if it happens [HW].
- **Record:** the `ev=slow` status lines for each Enter (`key_us` is the remount plus the reload). Also record which error appears when the card is pulled *without* an Enter, for example while choosing another role, and which reason the "Leave without it?" question gives then [HW]: "the saves can't be written right now" is expected. A stale mount answering Missing instead of failing would show "this role's save files are no longer the ones this game loaded or saved" while the card is simply out. A stale FatFs mount must read as Failed, never Missing: a Missing save would start the role over [HW]. (Since review round 4, a save first reads both slots and refuses if the newest reads as Missing, so a Missing read can no longer make a save overwrite the last good record. It still matters when the slots are opened: there a Missing save starts the role over.)
- **Failure:**
  - Enter does nothing;
  - a reboot, or a return to Launcher;
  - "Can't reach ..." with the card in;
  - a fresh start of the role after the fix;
  - changed save hashes;
  - "Saving failed!" after the same card is back (step 2; with the second card in step 3 it is expected).
- **Recovery:** switch off and on. Restore the content from `content/example/`, and the saves from the copies taken on the computer.

### Stage 5d: the adventure library (`cardputer`, #2)

The game opens on a library of every adventure in `/tandem/adventures`; each keeps its saves under its own `id` (firmware README, "SD card"). Needs a build that includes #2. The commands to prepare the card are in [docs/hardware-session-1.md](hardware-session-1.md#later-stage-the-adventure-library-2).

- **Card:** four folders in `/tandem/adventures`:
  - `example`: adventure A, `id = "example"`;
  - `second`: adventure B, a copy of the example with `id = "second"` and another title;
  - `third`: a copy of A that keeps `id = "example"`;
  - `zbroken`: an `adventure.toml` that doesn't load.
- **Do and expect:**
  1. Switch on. **Expect** the library in folder-name order: "The Two Keys (same id as third)", "The Second Copy", "The Two Keys (same id as example)", "zbroken (can't be loaded)". The two `example` copies and `zbroken` are dimmed. Choosing a dimmed entry shows its error; Escape opens the menu, where Choose another adventure goes back.
  2. Neither copy of `example` can be played. Take `third` off the card (or give it its own `id`) to play A, then switch on again.
  3. Choose A, choose a role and play a few actions. Menu → Choose another adventure. **Expect** the library, with A selected.
  4. Choose B, choose a role and play a few actions. Menu → Choose another adventure, then A again. **Expect** A's role to resume where it was.
  5. Switch off and on. **Expect** A and B each to resume their roles.
  6. On a computer, `/tandem/saves/` holds `example/` and `second/` only (and `_diag/` if the diagnostics build ran): no folder for `third` or `zbroken`.
- **Measure:** the library scan's time and heap. The diagnostics build's `library ...` line gives the scan time, heap kept and peak. In the game build, `ev=start` follows the first scan, and an `ev=slow` line follows each rescan (Choose another adventure, Enter on a library error). Record `key_us`, `heap_free` and `heap_min`.
- **Failure:**
  - a wrong order;
  - a duplicate that plays;
  - lost progress when returning to an adventure, or after the power cycle;
  - saves under the wrong `id`, or a save folder for `third` or `zbroken`;
  - a dimmed entry that can't be left without a power cycle.
- **Recovery:** switch off and on. Restore the card from `content/example/` and the saves copied on a computer.

### Stage 5e: both reference adventures, both roles (`cardputer`, after session 1's baseline)

Added 2026-12-12 (owner decision D6). Session 1 plays The Two Keys alone. This stage, run after that baseline in a later session with its own approval, puts both neutral reference adventures on the card and exercises what the game is for: both roles of each, literal and derived answers, independent saves, returning to the library, and restarting one role without touching the others. Card changes happen on the computer with the device off (USB unplugged, switch off). The exact commands are in [docs/hardware-session-1.md](hardware-session-1.md#later-stage-both-reference-adventures-d6).

- **Card:** `/tandem/adventures/example` ("The Two Keys", roles `archivist` and `gardener`) and `/tandem/adventures/lighthouse` ("The Dark Lighthouse", roles `keeper` and `pilot`), copied from `content/`. The saves from session 1 may stay.
- **Do and expect:**
  1. Switch on. **Expect** the library in folder-name order: "The Two Keys", "The Dark Lighthouse". Neither dimmed.
  2. **The Two Keys, both roles to an ending,** one after the other (Menu → Choose another role), following `content/example/walkthrough.toml`. Its answers are literal: what one role's scene shows is typed by the other role. **Expect** each correct answer to open the way, a wrong one to say so and change nothing, and each role's ending.
  3. **The Dark Lighthouse, both roles,** following `content/lighthouse/walkthrough.toml`. Its answers are derived: each is worked out from what both roles see (`derived_from`). **Expect** the derived answers to be accepted as the walkthrough gives them, a wrong one refused, and both endings. Record the role load time (`ev=slow`) and the heap after each load.
  4. **Library return and resume:** mid-role in one adventure, Menu → Choose another adventure, play a role of the other, then come back. **Expect** each role to resume where it was. Switch off and on: **expect** the same again.
  5. **Restart isolates one role:** switch off; on the computer, record the SHA-256 of every file under `/tandem/saves`. Switch on, Menu → Restart this role in one role of The Dark Lighthouse, confirm, take one action, switch off. On the computer, **expect** only that role's slot files to differ (or appear: a role that had saved once had only `slot0`); every other save file, the other role's and The Two Keys', keeps its hash. On the device, the restarted role starts over and the others resume.
  6. On the computer, the whole card compared with this stage's manifest: nothing changed outside `/tandem/saves`, and `/tandem/saves` holds `example/` and `lighthouse/` (and `_diag/` if the diagnostics build ran).
- **What it shows:** a person played both adventures on the device. That is interactive testing and, for these steps, hardware validation of one device and card; it is not proof that the puzzles are fair or fun, and the scripted walkthroughs (headless, CI) remain the evidence that every ending is reachable.
- **Failure:**
  - an answer the walkthrough gives refused, or a wrong one accepted;
  - a role that doesn't resume after Choose another adventure or a power cycle;
  - a restart that changes another role's or adventure's save files;
  - a save folder under any other name, or a change outside `/tandem/saves`;
  - a reboot, or "Saving failed!" with the card in.
- **Recovery:** switch off and on. Restore the card's content from `content/`, and the saves from the copies taken on the computer.

### Stage 6: with the Cap fitted (repeat stages 1–3 and 5)

- **Do:** switch off, fit the Cap with its antenna attached, repeat stages 1–3 and 5.
- **Expect:** the same results, in particular `SD self-test 6/6 ok` and saves that load (the radio's NSS is held high, so it stays off the shared SPI lines).
- **Failure:** SD errors only with the Cap fitted (bus contention, or 10 MHz too fast with the extra load).
- **Optional:** an SDR or spectrum view at 902–928 MHz shows no transmissions. The firmware has no radio code, so this is a sanity check only.

### Stage 7: as a Launcher guest (lab procedure)

- **Do (cardputer-lab):** install `cardputer` `firmware.bin` as a guest with the lab's gates, then start it from Launcher. Before and after, read back (read only) and hash the NVS, otadata and coredump partitions and check the MeshCore identity with the lab's tools.
- **Software reset:** with `cardputer-diag` installed the same way, type `reset` and Enter on the diagnostics screen; it calls `esp_restart()`. **Expect** (per the lab's Launcher research) the diagnostics build to come back, not Launcher.
- **Expect:** the game boots to the title screen. Power off and on returns to Launcher. A software reset returns to the game. NVS, otadata and coredump hashes unchanged; MeshCore identity unchanged; `flash_refused=0` in the status lines.
- **Failure:** any changed partition hash or identity check; the game not starting from Launcher (bootloader compatibility); Launcher not returning on power-on.
- **Recovery:** the lab's restore procedure, with its own approvals.

### Stage 8: save durability (later, many runs)

- Save repeatedly and cut the power (side switch, then battery removal if possible) during saves; afterwards the game must load the previous or the newest save, never nothing (ADR-0004). Repeat many times; record the card model. This is the only evidence about SD durability.
- Also: two devices playing the example together, typewriter speed, redraw rate and battery runtime.

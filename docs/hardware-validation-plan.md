# Hardware validation plan: Cardputer ADV firmware

A first plan for the owner to check the firmware on a real Cardputer ADV. **Nothing here has been executed.** Writing firmware to a device, opening a serial port and pulling power during a write are owner actions, and each stage needs the owner's approval when it is run. An approval covers one stage; it never carries over to a retry, a rollback or the next stage.

Status: firmware built and checked automatically (see [docs/research/embedded-platform.md](research/embedded-platform.md)); **hardware-validated: nothing yet.**

## Which device

- **Do not use the lab's existing Cardputer ADV for game testing** while it holds the MeshCore identity, unless the lab's backup procedure has been followed first: a verified full-flash backup and identity check as described in cardputer-lab's [`docs/guides/meshcore-identity-backup.md`](https://github.com/skwid138/cardputer-lab/blob/main/docs/guides/meshcore-identity-backup.md) (L1 full flash image, L2 verification), stored where the lab keeps private backups. A lost identity cannot be recreated.
- **Preferred:** a second, disposable Cardputer ADV for stages 1–5 (standalone). The game firmware is built to write nothing to the flash, but installing any firmware is itself a flash write.
- **Under Launcher** (stage 6) the install is done by Launcher on the lab's device, following the lab's own slot plan and gates. This repository supplies the image, its SHA-256 and its check report; deploying it is cardputer-lab's work.

## Preconditions (every stage)

1. A build at a recorded commit, from a clean tree (version without `.dirty`), whose `image-check.json` lists no failures. Record the commit, the environment and `firmware.bin`'s SHA-256.
2. A test microSD card, FAT32, holding no personal data. Copy `content/example/` to `/tandem/adventures/example/` on it. (exFAT cards will not mount; that is expected.)
3. The Cap LoRa-1262: stages 1–4 **without** the Cap. For stage 5 with the Cap fitted, follow the lab's rules: **antenna attached before power-on**, no hot-swapping the Cap. The game never uses the radio; the antenna rule protects the hardware anyway.
4. The device's side switch off before connecting or disconnecting anything.
5. Evidence to keep: the serial log (if the owner opens one), photos of the screen with only the example content visible, timings, and any failure messages. No personal material.

## How the firmware would be written (owner only, with approval)

- **Standalone, disposable device:** the owner builds, then writes with PlatformIO (`pio run -e <env> -t upload`) or writes the merged image from `firmware/cardputer/README.md` with esptool. Either writes the bootloader, partition table, `boot_app0.bin` and the app. If download mode is needed: side switch off, hold G0, connect USB-C, release G0 (cardputer-lab hardware reference).
- **Under Launcher:** only `firmware.bin`, through Launcher, per the lab's procedure (stage 6).
- **Recovery** for a standalone device: rewrite its previous firmware (or the lab's backup image) in download mode. The firmware never disables USB, JTAG or download mode and burns no eFuses.

## Stages

Each stage lists what to do, what should happen, what counts as a failure, and how to recover.

### Stage 0: legends (no power needed)

- **Do:** compare the printed key legends with the table in [docs/keyboard.md](keyboard.md#layout): which keys carry arrows, "esc", "del", "fn", "aa"/shift, "ctrl", "opt", "alt".
- **Expect:** the arrows on `;` `,` `.` `/`, Esc on `` ` ``, Del on Backspace.
- **Failure:** any difference. Record it; the key translation may need a change.

### Stage 1: boot and screen (`cardputer-diag`, no SD card)

- **Do:** write `cardputer-diag`, remove the SD card, switch on. Optionally open the USB serial console (115200).
- **Expect:** a "No SD card" screen in a 6 × 8 font, readable, right way up, the version line at the bottom matching the build. Serial: `[tandem] tandem-adventure 0.1.0+g...` and a `boot:` line with heap figures and `flash writes refused 0`. The `boot:` line is printed after the frame is allocated: **record its free heap and largest block**, the figures the engine's content-size limits depend on (estimate 230–280 KB).
- **Failure:** repeated boot banners (reboot loop), a blank or white screen, wrong orientation, `flash writes refused` above 0.
- **Recovery:** switch off; reflash the previous firmware in download mode.

### Stage 2: SD and frame (`cardputer-diag`, SD card in)

- **Do:** insert the card, press any key (retries the mount).
- **Expect:** the engine's test pattern: dark blue with a 1-pixel white border exactly on all four screen edges. Serial: `SD self-test 6/6 ok`, write and read times, `frame push avg ... us`.
- **Failure:** border missing on an edge or off by a few pixels (panel offsets), wrong colours (byte order), self-test below 6/6, frame push far above about 13 ms.
- **Recovery:** none needed on the device; the card can be reformatted on a computer.

### Stage 3: keyboard (`cardputer-diag`)

- **Do:** press keys and watch the diagnostics screen (and serial): every letter, digit and symbol, with and without Shift; Enter, Backspace, Tab, Space; Fn + `;` `.` `,` `/`; Fn + `` ` ``; hold an arrow and Backspace; Ctrl, Alt and Opt chords; type fast.
- **Expect:** each key shows the event in docs/keyboard.md's mapping table. A held arrow or Backspace starts repeating after about half a second, then about 14 per second. Ctrl/Alt/Opt chords, Fn + letters, Fn + Backspace and Fn + digits show nothing. No missed or doubled keys when typing quickly.
- **Failure:** wrong characters, missed keys, stuck repeats, phantom keys during three-key chords (record which), repeat timing that feels wrong.
- **Record:** the loop stack's minimum free bytes (the task has 16 KB) and the heap figures shown. Repeat after stage 4 once the real engine loads content.

### Stage 4: TOML cost (`cardputer-tomlprobe`, then `cardputer-tomlprobe-charconv`)

- **Do:** write each probe build with the card in, switch on.
- **Expect:** a "TOML probe ok" screen and serial report: each file's size and parsed-tree size, scene/action/item counts (archivist and gardener each with several scenes), free heap and low-water mark. Any key continues to the test pattern.
- **Failure:** "TOML probe FAILED", a crash or reboot during the parse, a tree size that would not fit the heap budget.

### Stage 5: with the Cap fitted (repeat stages 1–3)

- **Do:** switch off, fit the Cap with its antenna attached, repeat stages 1–3.
- **Expect:** the same results, in particular `SD self-test 6/6 ok` (the radio's NSS is held high, so it stays off the shared SPI lines).
- **Failure:** SD errors only with the Cap fitted (bus contention, or 10 MHz too fast with the extra load).
- **Optional:** an SDR or spectrum view at 902–928 MHz shows no transmissions. The firmware has no radio code, so this is a sanity check only.

### Stage 6: as a Launcher guest (lab procedure)

- **Do (cardputer-lab):** install `cardputer` `firmware.bin` as a guest with the lab's gates, then start it from Launcher. Before and after, read back (read only) and hash the NVS, otadata and coredump partitions and check the MeshCore identity with the lab's tools.
- **Expect:** the game boots (with the card: the test pattern now; the real game later). Power off and on returns to Launcher. A software reset returns to the game. NVS, otadata and coredump hashes unchanged; MeshCore identity unchanged; `flash writes refused 0` in the log.
- **Failure:** any changed partition hash or identity check; the game not starting from Launcher (bootloader compatibility); Launcher not returning on power-on.
- **Recovery:** the lab's restore procedure, with its own approvals.

### Later, once the engine exists

- Play the example adventure on two devices.
- **Save durability:** save repeatedly and cut the power (side switch, then battery removal if possible) during saves; afterwards the game must load the previous or the newest save, never nothing (ADR-0004). Repeat many times; record the card model. This is the only evidence about SD durability.
- Typewriter speed, redraw rate and battery runtime.

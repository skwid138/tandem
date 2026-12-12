# Audio: hardware, options and a recommendation

Optional sound for the game on the Cardputer ADV: subtle typewriter clicks, menu feedback, puzzle success and failure, and short cues. Desk research and probe builds done on 2026-12-10 on macOS (Apple silicon). **Nothing here has run on a device.**

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved. Sources are listed [at the end](#sources).

## Status

| State | What |
|---|---|
| Implemented | Engine cues and `Game::takeCues()`; `CueVoice`, the engine's cue sounds; cues in `tandem-headless play`'s JSON; `tandem-cues` (WAV files for listening); optional sound in the simulator (`--sound`, F10). Research probes: two firmware builds and an SDL program (see [Probe builds](#probe-builds)). **The firmware has no sound** |
| Automatically validated | Engine, headless, host and simulator tests ([What was built](#what-was-built-in-issue-4)); a targeted mutation check of the cue rules and the voice; UBSan over the cue and sound tests. The probes: both firmware builds pass the image check and the hazard audit and fit the slot budget; SDL2 opens a device with the `dummy` and `disk` drivers on the development Mac |
| Hardware-validated | **Nothing.** See [What only hardware can answer](#what-only-hardware-can-answer) |

## Summary

- **Hardware:** an ES8311 codec at I²C 0x18 on the internal bus (G8/G9, shared with the keyboard), I²S on G41/G43/G42, a mono NS4150B class-D amplifier into a 1 W 8 Ω speaker, and a 3.5 mm jack. The amplifier's enable line is driven only by the jack's detect circuit: software can neither switch the amplifier nor detect headphones. Nothing in the audio path goes through the Cap's I/O expander at 0x43 [V].
- **Sounds:** generate them procedurally (integer synthesis, no files), not from WAV assets on the SD card.
- **Engine:** a fixed enum of nine neutral cues. The engine queues them in a fixed ring and the platform drains them, like `needsRender()`/`render()`. The engine never touches audio hardware. Every cue goes with a visible change, so nothing depends on hearing. Built in issue #4.
- **Synthesis in the engine library:** a self-contained `CueVoice` that renders a cue to 16-bit PCM, deterministically. That keeps the simulator's samples identical to the device's, as ADR-0002 does for pixels, and lets host tests pin each cue's samples.
- **Firmware:** a minimal backend of our own: the eight ES8311 writes M5Unified uses for this board, an ESP-IDF `i2s_std` TX channel and one small task on core 0 that renders the cue straight into the DMA ring. It needs no PCM storage and about 6 KB of heap. M5Unified's `Speaker` class is the fallback, and a reference in the diagnostics build. Measured: +15 KB image for the probe of the minimal driver, +21 KB for M5Unified's `Speaker`. Both probes keep every build gate green.
- **Settings:** volume and mute live in RAM for the session. Persisting them later goes to the SD card through the engine's `Storage`, never to NVS or flash.
- **Defer:** SD audio assets, music and ambience loops, content-authored cues, persisted settings, mixing simultaneous cues. The microphone is out of scope; a gate should keep capture code out of the image.

## Hardware

| Item | Finding | |
|---|---|---|
| Codec | ES8311 (U6), mono DAC output from OUTP (pin 12) through C30 (22 µF) to net DAC_P; OUTN (pin 13) unconnected | [V] schematic [2] |
| Codec I²C | CCLK (pin 1) = G9, CDATA (pin 19) = G8, the internal bus. CE (pin 20) is tied to AGND | [V] [1][2] |
| Codec address | 0x18. M5Unified addresses it there (`es8311_i2c_addr0`), and the address's last bit follows CE (tied low) | [V] [3]; CE rule [S] [9] |
| I²S | SCLK (bit clock) G41, LRCK G43, DSDIN (data to the codec) G42, ASDOUT (codec to MCU) G46. The MCLK pin (pin 2) is unconnected, so the codec derives its master clock from SCLK | [V] [1][2][3] |
| Amplifier | NS4150B (U5), 3.3 V supply through FB3, input DAC_P through 100 nF and 100 kΩ, INN through 100 nF and 100 kΩ to AGND, output to a 2-pin speaker header J4 | [V] [2] |
| Speaker | 1 W, 8 Ω | [V] [1] |
| Amplifier enable | CTRL (pin 1) is net AMP_EN: pulled up to 3.3 V by R23 (10 kΩ), pulled low by Q4 (2N7002T), whose gate is HP_DET. No MCU pin and no I/O expander is on AMP_EN or HP_DET | [V] [2] |
| Headphone jack | J7 (PJ-342). Both channels are fed from DAC_P through R25 (10 Ω), with R42 (1 kΩ) to AGND: mono in both ears, straight from the codec, not through the amplifier. Pin 7 is the detect contact, through R40 (1 kΩ) to HP_DET | [V] [2] |
| Switching | "When a 3.5mm headphone jack is inserted, the speaker amplifier will be disabled." The circuit matches: a plug raises HP_DET, Q4 pulls CTRL low. The NS4150B runs with CTRL high or open and shuts down with CTRL low | [V] [1]; polarity [I] from [2]; CTRL [S] [10] |
| Amplifier power | Always enabled while no plug is in, whatever the firmware does. Quiescent current 3–4 mA at 3.6 V, depending on the datasheet revision | [V] [2]; current [S] [10] |
| Supply | The amplifier shares the 3.3 V rail (U4, SY8089 regulator) with the ESP32-S3 and the SD card | [V] [2] |
| Microphone | An analog MEMS microphone (U8) on the codec's MIC1 inputs | [V] [2] |
| Cap LoRa-1262 | The EXT header carries G3–G6, G8/G9 (the internal I²C), G13–G15, G39 and G40. None of the I²S pins are on it | [V] [1] |
| G43 | Also UART0 TX, which ESP-IDF uses as its primary console in these libraries (`CONFIG_ESP_CONSOLE_UART_NUM 0`). The serial port the firmware uses is USB-Serial/JTAG. Boot output on UART0 toggles G43 before any audio set-up, and once I²S takes the pad, UART0 output no longer reaches it | [V] [7] for the configuration; boot output and pad routing [I] |

The schematic's text and netlist were read from the PDF's text objects and its Altium bookmark tree (component → pins, net → pins), without rendering. So connectivity is [V], and the jack's switch polarity is [I].

## The shared I²C bus

- **Devices on G8/G9:** ES8311 0x18, TCA8418 keyboard 0x34 [V] [2], BMI270 IMU 0x69 (unused) [V] [2], and the Cap's expander at 0x43 through the EXT header (`docs/deployment.md`).
- **Who talks:** the loop task polls the keyboard every pass, about every 5 ms (`firmware/cardputer/src/keyboard.cpp`). M5Unified's `In_I2C` goes through M5GFX's I²C layer, which takes a per-port recursive mutex in `beginTransaction` and gives it back in `endTransaction` [V] [4]. Transactions from two tasks would therefore be serialized, not interleaved.
- **Audio's I²C traffic:** the eight codec writes, once at start-up [V] [3]. Volume and mute are applied in software, so playback needs no I²C at all. All I²C then stays on one task, the loop task, and there is no concurrency to reason about [I].
- **0x43 is never needed.** M5Unified writes a PI4IOE5V6408 at 0x43 only for Atom boards with an Atomic Echo base (`_speaker_enabled_cb_atomic_echo`) and creates I/O expanders on the ESP32-S3 only for StamPLC, ChainCaptain, PaperMono and StopWatch. Those paths are linked today but unreachable, because the firmware fixes the board (`BOARD_ID=24`) [V] [3]; linked [V] probe builds.

## What the libraries do

**M5Unified 0.3.1 with `internal_spk = true` on the ADV** [V] [3]:

- `M5.begin()` only fills in the speaker configuration: BCK G41, WS G43, DOUT G42, no MCK, `I2S_NUM_1`, magnification 16, mono, 48 kHz, DMA 8 × 256 frames, task priority 2, not pinned. Nothing touches the codec yet.
- `Speaker.begin()` runs when called, or otherwise lazily on the first `play*()`/`tone()` call, from whichever task calls first. It runs the board callback `_speaker_enabled_cb_cardputer_adv`, then sets up I²S and creates `spk_task` with a stack of 1,536 + 4 × `dma_buf_len` bytes.
- **The callback writes eight registers at 0x18 and nothing else:** 0x00 = 0x80 (power on), 0x01 = 0xB5 (MCLK from SCLK), 0x02 = 0x18 (×8), 0x0D = 0x01 (analog power up), 0x12 = 0x00 (DAC power up), 0x13 = 0x10 (headphone drive on), 0x32 = 0xBF (DAC volume 0 dB), 0x37 = 0x08 (bypass the DAC equalizer). The register meanings are M5Unified's comments.
- **`Speaker.end()` writes nothing on the ADV**: its "disabled" table is empty, so the codec stays powered.
- **No NVS, Preferences or flash writes** anywhere in `Speaker_Class` or the ADV callbacks. M5Unified's only NVS user is the IMU calibration, which is disabled. M5GFX's autodetect write is already avoided by the fixed board.
- `setVolume()` is a software gain. On ESP32-S3, M5Unified writes the I²S clock dividers itself in `spk_task` instead of leaving them to the driver (`M5UNIFIED_I2S_DRIVER_MANAGED_CLK 0`).
- `playRaw()` keeps a pointer, not a copy, until the task releases it. On an explicit channel with no free queue slot it waits; on automatic channel selection it returns false.
- When idle, the task writes a few buffers of zeros, then blocks on a notification. It uses no CPU, while the I²S clock keeps running.

**M5Cardputer 1.2.0** only aliases `M5.Speaker` and has no audio code [V] [5].

**ESP-IDF v5.5.5 I²S (`esp_driver_i2s`)** [V] [6]:

- A DMA buffer is `dma_frame_num × active slots × bytes per sample`: mono 16-bit with 256 frames is 512 B. Buffers are allocated from internal DMA-capable RAM.
- With `auto_clear`, the ISR zeroes each buffer once it has been sent, so silence costs no CPU beyond the end-of-buffer interrupt.
- The ISR queues finished buffers first in, first out, and drops the oldest when the queue is full. `i2s_channel_write()` fills the oldest one first, which is the next one the DMA will play. A cue written after silence is therefore heard within about one or two buffer periods [I from V].
- The ISR is IRAM-safe in these libraries (`CONFIG_I2S_ISR_IRAM_SAFE 1`) [V] [7]. No flash write ever disables the cache, because the firmware refuses them all, so playback never stalls on the flash [I].

## Options

### Sounds: procedural or SD-card assets

| | Procedural (recommended) | WAV files on the SD card |
|---|---|---|
| Flash | a few KB of code and tables [I] | none |
| RAM | none if rendered while it plays; otherwise the PCM | the whole clip if preloaded (16-bit mono: 96 KB/s at 48 kHz, 32 KB/s at 16 kHz), or a streaming buffer [I] |
| SD | none | reads while playing, on a card already shared with saves and with the radio's SPI lines; one of the two file slots the mount allows (`kSdMaxOpenFiles`). FatFs serializes volume access between tasks (`FF_FS_REENTRANT 1`) [V] [7] |
| Pipeline | none | authoring, format and size limits, validator checks, licences, and privacy (a recorded voice is personal material) |
| Tests | bit-exact on the host | file parsing, plus everything above |
| Suits | clicks, blips, chimes, short figures | speech, real recordings, long music |

### Firmware playback: M5Unified `Speaker` or a minimal driver

| | M5Unified `Speaker` | Minimal driver (recommended) |
|---|---|---|
| Image (measured) | +21,056 B | +15,040 B (I²S driver about 9 KB of it) |
| IRAM (measured) | +796 B | +504 B |
| Heap [I from V] | DMA 2 KB + task 2.5 KB + driver objects, **plus caller-owned PCM** kept until it is released | DMA 2 KB + task 3 KB + driver objects ≈ 6 KB, no PCM storage |
| Clocking | its own divider writes, its own source-clock assumption | ESP-IDF's documented clock API |
| Mixing and resampling | 8 channels, float, linear interpolation | one voice; a new cue preempts by priority |
| Our code | about 20 lines | about 150 lines plus host tests |
| Samples played | the engine's PCM, resampled and scaled | exactly the engine's PCM |
| Hardware confidence | M5Stack's own path for this board [S] | the same codec writes, our I²S set-up [HW] |

A third option, filling the DMA ring from the loop task with no task of its own, was rejected: content loads and the 13 ms frame push would starve it, and sounds would break up [I].

## Probe builds

Throwaway changes in a scratch clone of `9efbdfd`, built with the repository's pinned PlatformIO set-up. Packages and libraries were APFS clones of an existing checkout, so nothing was downloaded [V]:

- **Baseline:** unchanged.
- **Probe A (M5Unified `Speaker`):** `internal_spk = true`, `dma_buf_count = 4`, `dma_buf_len = 256`, `task_pinned_core = 0`, `Speaker.begin()` in `setup()`, and a `playRaw()` of a static 320-sample click on every key.
- **Probe B (minimal driver):** the same eight codec writes through `M5.In_I2C`, an `i2s_std` TX channel (`I2S_NUM_1`, 16 kHz, 16-bit mono in both slots, 4 × 256 frames, `auto_clear`), and a task pinned to core 0 that copies queued clips with `i2s_channel_write`.

| Build | Image (B) | Slot | `.flash.text` / `.flash.rodata` | IRAM text | Static RAM | Image check and hazard audit |
|---|---|---|---|---|---|---|
| Baseline | 706,784 | 0xB0000 | 457,568 / 141,748 | 65,895 | 28,412 | pass |
| Probe A | 727,840 (+21,056) | 0xC0000 | 473,296 / 145,904 | 66,691 | 29,092 (+640 test buffer, +40) | pass, no failures |
| Probe B | 721,824 (+15,040) | 0xC0000 | 467,884 / 145,936 | 66,399 | 29,092 (+640 test buffer, +40) | pass, no failures |

[V, measured.] The baseline reproduced byte-identically twice (SHA-256 `33780dfe…52ac`). In all three builds the audit reports the same still-linked watched symbols (Arduino's rollback helpers, `nvs_set_u32` from M5GFX, `esp_rom_spiflash_write_enable`), so the audio code added none. Neither probe links microphone capture (`Mic_Class::begin`, `i2s_channel_read`). The static stack bound for the loop task is 13,040 B in the baseline and 13,072 B in probe A (16,384 B available): the audio call adds 32 B to `handle()`'s frame [V, `stack_bound.py`]. The bound doesn't follow M5Unified's internal paths, but they are siblings of the content-load path, not part of it [I].

**Reproduce:** the probe sources are kept beside this document in `docs/research/audio-probes/` (`probe-a-m5unified-speaker.diff`, `probe-b-main.diff` and `probe-b-audio_probe.cpp`, which goes in `firmware/cardputer/src/`). Apply one to a clean clone of `9efbdfd`, then build as in `firmware/cardputer/README.md`:

```sh
cd firmware/cardputer
PLATFORMIO_CORE_DIR="$PWD/../../.cache/platformio" PLATFORMIO_SETTING_ENABLE_TELEMETRY=no ../../.cache/pio-venv/bin/pio run -e cardputer
```

The SDL probe, from the repository root (it writes `out/sdl-disk.raw`):

```sh
mkdir -p out
cc $(sdl2-config --cflags) docs/research/audio-probes/sdl_audio_probe.c $(sdl2-config --libs) -o out/sdl_audio_probe
SDL_AUDIODRIVER=dummy out/sdl_audio_probe
SDL_AUDIODRIVER=disk SDL_DISKAUDIOFILE="$PWD/out/sdl-disk.raw" out/sdl_audio_probe
```

## Recommendation

1. **Engine first, behind a cue queue.** Add the cue enum and the queue to the engine, cue capture to the headless runner, and the synthesis module with golden tests. All of this is testable now, with no hardware. *Done in issue #4.*
2. **Simulator audio next,** from the same synthesis, through SDL2's queue API. It is optional at run time and silent if SDL has no audio. *Done in issue #4.*
3. **Firmware last, as its own issue:** the minimal driver below, with an audio check in the diagnostics build. Validate on hardware before sound is on by default on the device.
4. **Not now:** SD assets, music and ambience, content-authored cues (a content-format change), persisted settings, simultaneous cues. Never: the microphone.

## Engine cue design (built)

### The cues

Nine, in `engine/include/tandem/cue.hpp`: `Reveal`, `Keystroke`, `Move`, `Select`, `Back`, `Accepted`, `Rejected`, `Ending`, `Problem`, with stable lowercase names from `cueName()`. The first proposal's `ItemGained` was dropped: an action that gives an item without text, only a `goto`, shows no item on screen, so the cue would have carried information the screen doesn't.

`Game::takeCues(Cue* out, std::size_t capacity)` copies the pending cues, oldest first, and keeps what doesn't fit. It never allocates. The `Game` keeps them in a fixed ring of 16 (`engine/src/cues.hpp`); when the ring is full, new cues are dropped and counted, so a platform that never drains loses only cues that came after the ring filled.

**When each cue comes:**

- `Reveal`: in `tick()`, when the typewriter shows more text, at most once per 50 ms of *reveal* time (`RevealPacer`). The rate is the same at any tick rate, so a test sees exactly what a device would. The key that completes a reveal makes no cue: it "does nothing else".
- `Accepted` and `Rejected`: where `submitAnswer()` judges an answer. Enter on an empty line makes none.
- Everything else comes from what a key visibly changed (`cuesForKey`), comparing a few fields before and after the key: screen, menu confirmation, scene, selection, scroll, input length, how many errors have been shown, and the save-failed flag.
  - `Problem` when an error is shown or a save newly fails. An error is shown when a load fails, when Enter on the error screen retries and fails again (each failed attempt), and when a restart out of unreadable saves can't be written. Going back to an error already shown, from its menu, is navigation (`Back`, or `Select` for Continue). A successful retry is the ordinary screen change (`Select`), and so is the confirmed restart that starts the role over.
  - `Ending` when an ending screen appears because an action got there: the scene changed with this key, or the key left the message of an action that moved. Returning to an ending from the menu or the inventory, coming back after a refused restart, or choosing a role whose story is over is ordinary navigation.
  - Then, only if the key queued nothing so far, at most one of: `Select` or `Back` (by the key's command) when the screen or the menu's confirmation changed; `Keystroke` when the prompt's input changed; `Move` when the selection or scroll moved. A key that changes nothing, such as Down on the last entry, is silent.
- Starting or reloading a game makes no cue.

**Accessibility:** every cue goes with something on screen: new text, a new screen, a moved selection, a typed character, a message, the error screen or the footer's "Saving failed!". Sound adds nothing that playing silently misses. Content-authored cues (deferred) would need the validator to require visible text on the same action.

### The synthesis: `CueVoice`

`engine/include/tandem/sound.hpp`, in the engine library and unknown to `Game`. Like the engine-owned framebuffer (ADR-0002), it lets the simulator and a device play the same samples.

- **Sounds:** each cue is up to four notes: triangle or square tones from a C major chord and neighbours, or fixed-seed LFSR noise for the ticks, with linear fades at both ends of every note. Lengths range from 4 ms (`reveal`) to 480 ms (`ending`). The recipes are a table in `engine/src/sound.cpp`, for the owner to tune by ear with `tandem-cues`.
- **Levels:** `Off`, `Quiet`, `Normal`, `Loud`, with peaks at 12 %, 25 % and 50 % of full scale. Loud stays at half scale because the device's codec drives headphones directly. Every sample is capped at the level's peak.
- **One voice:** a cue replaces the one playing if its priority is at least as high (Problem > Ending > Accepted = Rejected > Select = Back > Move > Keystroke > Reveal); a lower one is dropped. The replaced cue fades out over 0.25 ms, and every attack is at least that long (a `static_assert`), so the two never add up beyond the peak. `Off` silences at once with the same fade.
- **Determinism:** integer arithmetic only, no clock, no `rand()`; no heap, so a device can render from an audio task. UBSan reports nothing over the cue and sound tests [V]. Each cue's samples at 48 kHz and `Normal` are pinned by an FNV-1a hash in `engine/tests/test_sound.cpp`. The hashes were computed with Apple clang. That GCC on the ESP32-S3 gives the same samples is [I] from the integer-only code: there is no on-device check yet.

### Headless capture and listening

- `tandem-headless play` adds `"cues": [{"step": n, "cue": "<name>"}, ...]`, with step 0 for the start and the step numbers of `--screenshots-dir`. `"version"` stays 1 because the field only adds to the report (`platform/headless/README.md`).
- `tandem-cues --out-dir <dir> [--level ...] [--rate ...]` writes each cue as a 16-bit mono WAV and reports its length and hash. At the defaults the hashes are the ones the engine test pins.

### Simulator audio

- Off by default. `--sound` or F10 starts SDL's audio subsystem and opens one 48 kHz 16-bit stereo device; F10 closes it again. F10 was free, and isn't next to F6, which resets a role.
- Each view has its own `CueVoice`: the left player in the left channel, the right player in the right, a single view in both.
- Every frame, the main thread drains each game's cues into its voice (or drops them while sound is off). While a voice plays, it tops up SDL's queue to 50 ms with `SDL_QueueAudio`. There is no callback and no lock, and no game state is touched from SDL's thread. While every voice is idle nothing is queued, so a new cue doesn't wait behind silence.
- If audio can't start, the log says `sound unavailable: <why>` and the simulator runs silently.
- **Tests:** without a device: the option, F10, the queueing function and the channel mapping. Under `SDL_AUDIODRIVER=dummy`: F10 on and off, cues from either view reaching the queue, the queue running dry after a cue, a missing driver logged and silent, and a `--sound` smoke run. The `disk` driver resamples to 44.1 kHz in SDL3 [V, probe], so sample-exact checks stay with `CueVoice`.

## Proposed firmware backend

**Parts:**

| File | Role | Tests |
|---|---|---|
| `firmware/cardputer/src/es8311.{hpp,cpp}` | the eight writes as a table, behind a write-only bus interface (like `Tca8418Bus`); false on any NACK | host: writes only to 0x18, exactly this sequence, a failure stops and reports |
| `firmware/cardputer/src/cue_audio.{hpp,cpp}` | `begin()`, `post(Cue)`, `setLevel()`; owns the I²S channel, a queue of 8 cues and the task | host: cue-queue policy; device: [HW] |

**Start-up** (in `setup()`, after the keyboard and before content loads):

1. Write the codec table from the loop task. On a NACK, audio is off for the session, the boot report says so, and the game continues.
2. Create an I²S TX channel on `I2S_NUM_1`: Philips, 16-bit mono in both slots, **48 kHz** (the rate M5Unified uses for this codec, so the least hardware risk), DMA 4 × 256 frames, `auto_clear`. Then enable it.
3. Create a 3 KB task at priority 2, pinned to core 0. The loop task runs on core 1 (`CONFIG_ARDUINO_RUNNING_CORE 1`) [V] [7], and no Wi-Fi or Bluetooth runs on core 0.

**The task:**

- It blocks on its queue while the voice is idle, and polls the queue between chunks while it plays.
- For each chunk, `CueVoice::render()` writes 256 samples (512 B, on the task's stack) and `i2s_channel_write(..., portMAX_DELAY)` paces the loop.
- When the voice ends it stops writing, and `auto_clear` plays silence.
- The `CueVoice` belongs to the task alone. The loop task only sends cue ids and levels through the queue with `xQueueSend(..., 0)`, which never waits.

**The loop:** after `keyboard.poll()` and `game->tick()`, drain `takeCues()` and post each cue. Nothing else changes, and the 5 ms keyboard polling is untouched.

**Volume and mute:**

- Four levels (off, quiet, normal, loud) as a digital gain in `CueVoice`. No codec register is written after start-up.
- The level lives in RAM for the session, from a compile-time default (`-D TANDEM_SOUND_LEVEL=1`).
- Changing it in play needs a menu entry in the engine, because every binding lives in the engine's key table. That entry is a proposal for the coordinator.
- **Not in NVS**: it is shared with Launcher and MeshCore, and `nvs_flash_init` is a no-op stub, so it isn't even initialized. Not in Preferences, EEPROM or flash, which are forbidden by the gates.
- If a persisted setting is wanted later: a small file in the saves root through the engine's `Storage` (`write()` is true only once durable). A missing or corrupt file means the defaults, with the same fault-injection tests as saves. `RTC_NOINIT` memory would survive a software reset but not a power cycle, which is not worth the complexity [I].

**Resource budget** (48 kHz, 4 × 256 DMA frames):

| Item | Cost | |
|---|---|---|
| Image | ≈ +17–19 KB (probe B's +15,040 B plus the synthesis and the backend), slot 0xC0000 of 0x200000 | [V] + [I] |
| IRAM | +504 B (the IRAM-safe I²S ISR) | [V] probe B |
| Static RAM | under 100 B | [V] probe B + [I] |
| Heap | DMA 2,048 B, descriptors and driver objects about 0.7 KB, task stack 3,072 B, task control block and queue about 0.5 KB: **≈ 6.3 KB**, against an estimated 230–280 KB free after the frame buffer (`docs/research/embedded-platform.md`) | [I from V] |
| Loop-task stack | unchanged except a drain loop; the worst case stays the content load (13,040 B of 16,384 B) | [I]; [V] baseline |
| CPU | while a cue plays: 1.2–2.4 million cycles per second, under 1 % of one 240 MHz core. Idle: about 188 end-of-buffer interrupts per second, and the task is blocked | [I] |
| Latency | one or two 5.3 ms DMA periods plus a task wake-up: about 5–11 ms | [I from V] |
| I²C | 8 writes at start-up, on the loop task | [V] design |
| Concurrency | SD (SPI2), display (SPI3) and I²S each have their own peripheral and DMA channel. A blocking content load or frame push on core 1 doesn't starve audio on core 0 | [I] |

**Gates:** the probes show that the existing gates stay green [V]. Proposed additions, each proven by a deliberately broken build like the existing gate mutants:

- Forbid microphone capture: `m5::Mic_Class::begin`, `m5::Mic_Class::record*` and `i2s_channel_read`. The device has a microphone, and the game must never be able to record.
- With the minimal driver, forbid `m5::Speaker_Class::begin`, so that two drivers can never claim `I2S_NUM_1`. If the diagnostics build uses `Speaker` as a reference, apply this to the game build only.

**Diagnostics build:**

- An audio page: codec ACK, I²S state, the audio task's stack high-water mark, heap before and after audio starts, and queue drops.
- A key that plays each cue in turn, and one that plays a 1 kHz reference tone, to check the pitch with a phone tuner app.

## Risks

| Risk | Mitigation | |
|---|---|---|
| The codec state left by another firmware (Launcher, MeshCore) survives a software reset; M5Unified's partial init may not override it | consider a codec soft reset before the table; check against the ES8311 datasheet's register map, which was not read here | [?][HW] |
| M5Unified writes the codec before starting the I²S clock; its microphone code notes that some ES8311 writes are ignored without a clock | keep M5Unified's order first; if there is no sound, write 0x0D again once the clock runs | [?][HW] |
| A pop when the codec powers up or I²S starts, through the always-on amplifier | do it once at boot, during the "Starting..." screen; never power-cycle the codec | [HW] |
| Headphones get the codec output directly | default level quiet; cap the gain; measure before any level above quiet ships | [HW] |
| Loud square waves on the 3.3 V rail with a weak battery | quiet default, bounded peak in the recipes (a host test); the brownout notice already exists | [HW] |
| Speaker drive at 3.3 V into 8 Ω is well below the 3 W rating (which is at 5 V into 4 Ω) | fine for UI sounds; judge loudness by ear | [S] [10]; [HW] |
| Something re-routes UART0 to G43 later (e.g. `Serial0.begin`) and steals LRCK | the firmware's serial port is USB; never begin `Serial0` | [I] |
| One more task and 6 KB less heap | measured in the diagnostics build; the budget is small next to the frame buffer | [HW] |

## What only hardware can answer

1. Sound at all: the eight-write init, our I²S set-up, through the speaker.
2. Pitch: our I²S clock with the ES8311 deriving MCLK as SCLK × 8. Check with the 1 kHz reference tone.
3. Codec state after Launcher or MeshCore ran, and whether a reset is needed.
4. Pops at start-up, at the start and end of a cue, and when a plug goes in or out.
5. Loudness at each level, on the speaker and on headphones.
6. That a plug silences the speaker (the documented behaviour).
7. Brownout margin with loud cues on a low battery.
8. Keyboard: no new FIFO overflows or delays while cues play; the frame push time unchanged.
9. The heap cost, and the audio task's stack high-water mark.
10. Idle hiss, and the amplifier's quiescent current.
11. Behaviour under Launcher, across app switches.

## What was built in issue #4

| Part | Where | Tests |
|---|---|---|
| Cues, ring, pacing, key rule, `Game::takeCues()` | `engine/include/tandem/cue.hpp`, `engine/src/cues.{hpp,cpp}`, a few lines in `engine/src/game.cpp` | `engine/tests/test_cues.cpp`; no allocation in `test_allocation.cpp` |
| `CueVoice` | `engine/include/tandem/sound.hpp`, `engine/src/sound.cpp` | `engine/tests/test_sound.cpp` (lengths, bounds, fades, pitch, chunking, priorities, Off, golden hashes); no allocation |
| Cues in `play` JSON | `platform/headless/cue_report.{hpp,cpp}` | `platform/headless/tests/test_cli_cues.cpp` |
| `tandem-cues`, WAV writer | `platform/headless/cue_audition.{hpp,cpp}`, `cues_main.cpp`; `platform/host/wav_writer.{hpp,cpp}` | `test_cue_audition.cpp`, `test_wav_writer.cpp`, `tandem_cues_*` |
| Simulator sound | `platform/desktop/sound_output.{hpp,cpp}`, small changes to the simulator, options and key mapping | `test_sound_output.cpp`, `test_simulator_sound.cpp`, `tandem_sim_smoke_sound` |

**Mutation check.** `python3 -I engine/tests/cue_mutation_check.py <scratch-dir>` breaks 39 predicates, one at a time, in a clean export of HEAD, using `mutation_check.py`'s runner. They cover the ring, the pacing, `cuesForKey`, what `game.cpp` feeds it, and the voice's priority, fades, Off and noise seed. At `1f9067a` (rebased on the error-screen retry, #1), 36 are killed and 3 are equivalent, and every mutant builds [V]; the script says why:

- `K5`: an ending screen's scene can't change.
- `G2`: a key that completes a reveal changes nothing visible.
- `V7`: the hard cap never triggers with the current recipes.

## Next steps for issue #4

- **Firmware backend:** the [proposed firmware backend](#proposed-firmware-backend): the minimal ES8311 and `i2s_std` driver with a task on core 0 rendering `CueVoice` into the DMA ring.
  - Estimate: image ≈ +17–19 KB (probe B's +15 KB plus `CueVoice` and the backend), IRAM +0.5 KB, heap ≈ 6.3 KB, CPU under 1 % of a core while a cue plays, latency about 5–11 ms.
  - Already measured on this branch (`1f9067a` against its base `a79ac75`, `cardputer` environment, scratch clone): the firmware builds with GCC 14 and `-Werror`, and links the cue queue and rules through `Game::handleKey`. That costs +576 B of image (709,936 B against 709,360 B; slot unchanged at 0xB0000) and no static RAM; the ring lives in the heap-allocated game. `CueVoice` isn't linked until a backend uses it. The image check and hazard audit report no failures [V].
  - Includes the diagnostics page with a 1 kHz pitch check.
  - Then a hardware session for the [list below](#what-only-hardware-can-answer).
- **Firmware gates:** no microphone capture, and no M5Unified `Speaker_Class::begin` beside the own driver; each proven by a deliberately broken build.
- **Sound setting in play:** an entry in the in-game menu. Deferred because the menu is changing for the adventure library (#2). Until then, the device's level is a compile-time default.
- **Persisted sound setting:** a small file in the saves root through `Storage`, defaults on any error, with the saves' fault-injection tests. Never NVS.
- **Owner decisions:** whether sound is on by default on the device, and at which level, after hearing it on the hardware; the sounds themselves (tune the recipes with `tandem-cues`, then update the golden hashes).

## Sources

Accessed 2026-12-10.

1. M5Stack docs, Cardputer-Adv (K132-Adv): audio pin table (ES8311 G8/G9/G41/G46/G43/G42), NS4150B with a 1 W 8 Ω speaker, the 3.5 mm jack and "When a 3.5mm headphone jack is inserted, the speaker amplifier will be disabled.", EXT 2.54-14P pin table. https://docs.m5stack.com/en/core/Cardputer-Adv
2. Cardputer-Adv schematic v1.0 (2025-06-20), `Sch_M5CardputerAdv_v1.0_2025_06_20_17_19_58.pdf`, SHA-256 `9553f5ee22b6e5f29a385388192e42c5ff76f16281b6f7ea9418f7b62a2d48b0` (the same file as keyboard.md's source 3). https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1178/Sch_M5CardputerAdv_v1.0_2025_06_20_17_19_58.pdf. Decompressed with qpdf 12.4.2 (`--qdf --object-streams=disable`). The bookmark tree (sheet `IMU.SchDoc`: components, nets and their pins) was read with `docs/research/audio-probes/pdf_outline.py` (Python 3.15, standard library), and the visible text with `grep` on its `Tj` strings. No rendering.
3. m5stack/M5Unified 0.3.1 (`fb20bf9`), as installed by PlatformIO: `src/M5Unified.inl` (`_speaker_enabled_cb_cardputer_adv`, `in_i2c_bulk_write`, `es8311_i2c_addr0`, `pi4io1_i2c_addr`, `_begin_audio`, the I/O-expander set-up), `src/M5Unified.hpp` (GPIO46 release), `src/utility/Speaker_Class.{hpp,inl}`, `src/utility/m5unified_i2s.h`, `src/utility/IMU_Class.inl` (its NVS use). https://github.com/m5stack/M5Unified/tree/0.3.1
4. m5stack/M5GFX 0.3.1 (`504242a`): `src/lgfx/v1/platforms/esp32/common.inl` (`i2c_context_t::lock`, `beginTransaction`, `endTransaction`). https://github.com/m5stack/M5GFX/tree/0.3.1
5. m5stack/M5Cardputer 1.2.0 (`2d4fa6646e4e5b47e0af96214b003aa7b15b8d81`): `src/M5Cardputer.h`. https://github.com/m5stack/M5Cardputer/tree/1.2.0
6. espressif/esp-idf v5.5.5 (`b774170ff46c393eeb5e495ea37936038d3f4f4f`): `components/esp_driver_i2s/i2s_common.c` (SHA-256 `4dd53bd7…76b5`: `i2s_get_buf_size`, `i2s_alloc_dma_desc`, `i2s_dma_tx_callback`, `i2s_channel_write`), `i2s_std.c` (`ad1698e2…a7dd`), `i2s_private.h` (`157bb28a…d36d`). https://github.com/espressif/esp-idf/tree/v5.5.5/components/esp_driver_i2s
7. `framework-arduinoespressif32-esp32s3-libs` 3.3.12: `qio_qspi/include/sdkconfig.h` (`CONFIG_I2S_ISR_IRAM_SAFE`, `CONFIG_ESP_CONSOLE_UART_NUM`, `CONFIG_ARDUINO_RUNNING_CORE`, `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ`), `include/esp_driver_i2s/include/driver/{i2s_common.h,i2s_std.h}`, `include/fatfs/src/ffconf.h` (`FF_FS_REENTRANT`).
8. SDL: Homebrew `sdl2-compat` 2.32.74 on `sdl3` 3.4.20. Probe `docs/research/audio-probes/sdl_audio_probe.c`, built with Apple clang 21.0.0, run with `SDL_AUDIODRIVER=dummy` and `SDL_AUDIODRIVER=disk`.
9. ES8311 address rule (seven-bit `0011 00x`, x = CE), as quoted from the ES8311 datasheet Rev 7.0 in search results; the datasheet itself was not read [S].
10. NS4150B datasheet (Nsiway, V1.1, June 2022): CTRL high or open = on, low = shutdown; quiescent 4 mA at 3.6 V (3 mA in an earlier revision); 3 W into 4 Ω at 5 V. Seen through search results, not read in full [S]. https://micros.com.pl/mediaserver/ULNS4150b_NSIWAY_0001.pdf, https://dl.espressif.com/dl/schematics/NS4150B.pdf
11. This repository: `firmware/cardputer/` (`platformio.ini`, `src/main.cpp`, `src/keyboard.cpp`, `src/flash_guard.cpp`, `scripts/post_build.py`, `scripts/stack_bound.py`), `docs/deployment.md`, `docs/research/embedded-platform.md`, `docs/adr/0002-engine-owned-framebuffer.md`, `engine/src/game.cpp`, at `9efbdfd`.

## Limitations

- The ES8311 and NS4150B datasheets were not read directly. Codec register meanings come from M5Unified's comments, and amplifier facts from search excerpts.
- The schematic's switch polarity and the PJ-342 pinout are inferred. The documented behaviour agrees with the inference.
- The probes measure size and gates only. Probe B's I²S configuration differs from the recommendation (16 kHz, not 48 kHz), which doesn't change its code size.
- The heap, CPU and latency figures are computed from source, not measured.
- No sound was produced or heard. The cue recipes were designed on paper and checked by tests (lengths, peaks, fades, pitch, noise) and `afinfo`; nobody has listened to them yet. (Update 2026-12-11: the owner has since listened to the cues in the simulator on a Mac, and they worked. That is a smoke test of the desktop audio, not an audition of every cue, and still says nothing about the device.)
- The golden hashes were computed with Apple clang only.

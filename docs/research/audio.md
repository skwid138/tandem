# Audio: hardware, options and a recommendation

Optional sound for the game on the Cardputer ADV: subtle typewriter clicks, menu feedback, puzzle success and failure, and short cues. Desk research and probe builds done on 2026-12-10 on macOS (Apple silicon). **Nothing here has run on a device.**

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved. Sources are listed [at the end](#sources).

## Status

| State | What |
|---|---|
| Implemented | Nothing in the game. Two throwaway firmware probes and an SDL probe, built in a scratch clone (see [Probe builds](#probe-builds)) |
| Automatically validated | Both firmware probes build, pass the image check and the hazard audit unchanged, and fit the slot budget. SDL2 opens an audio device with the `dummy` and `disk` drivers on the development Mac |
| Hardware-validated | **Nothing.** See [What only hardware can answer](#what-only-hardware-can-answer) |

## Summary

- **Hardware:** an ES8311 codec at I²C 0x18 on the internal bus (G8/G9, shared with the keyboard), I²S on G41/G43/G42, a mono NS4150B class-D amplifier into a 1 W 8 Ω speaker, and a 3.5 mm jack. The amplifier's enable line is driven only by the jack's detect circuit: software can neither switch the amplifier nor detect headphones. Nothing in the audio path goes through the Cap's I/O expander at 0x43 [V].
- **Sounds:** generate them procedurally (integer synthesis, no files), not from WAV assets on the SD card.
- **Engine:** a small fixed enum of neutral cues. The engine queues them in a fixed ring and the platform drains them, like `needsRender()`/`render()`. The engine never touches audio hardware. Every cue goes with a visible change, so nothing depends on hearing.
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

1. **Engine first, behind a cue queue.** Add the cue enum and the queue to the engine, cue capture to the headless runner, and the synthesis module with golden tests. All of this is testable now, with no hardware.
2. **Simulator audio next,** from the same synthesis, through SDL2's queue API. It is optional at run time and silent if SDL has no audio.
3. **Firmware last, as its own issue:** the minimal driver below, with an audio check in the diagnostics build. Validate on hardware before sound is on by default on the device.
4. **Not now:** SD assets, music and ambience, content-authored cues (a content-format change), persisted settings, simultaneous cues. Never: the microphone.

## Proposed engine cue design

### The cues

```cpp
// engine/include/tandem/cue.hpp
namespace tandem {
// A sound the game would like to make: neutral, payload-free, never the only
// signal. A platform decides what each one sounds like, or plays nothing.
enum class Cue : std::uint8_t {
  Reveal,      // the typewriter showed more text (at most one per 50 ms of reveal time)
  Keystroke,   // a character typed or erased at a prompt
  Move,        // the selection or the scroll position changed
  Select,      // a role, action or menu entry was chosen; a message was dismissed
  Back,        // Back/Escape left a screen, a menu or a prompt
  Accepted,    // a prompt's answer was accepted
  Rejected,    // a prompt's answer was rejected
  ItemGained,  // an action put an item in the inventory
  Ending,      // an ending scene was reached
  Problem,     // a save failed, or the error screen appeared
};
inline constexpr std::size_t kCueCount = 10;
const char* cueName(Cue cue);  // "reveal", "keystroke", ...: stable, for JSON and logs
}  // namespace tandem
```

**Emission rules** [I, from `engine/src/game.cpp`]:

- `tick()`: `Reveal` when newly revealed characters include a printable non-space, at most once per 50 ms of reveal time (`revealMs`). That is deterministic and caps the rate at 20 per second whatever the tick rate. The key that finishes a reveal makes no cue, because it "does nothing else".
- Lists, scrolling, prompts, menus: `Move` only when the position actually changed, so pressing at a list's end is silent. `Select` on a choice, `Back` on leaving, `Keystroke` on typing and erasing, `Accepted` or `Rejected` from `submitAnswer()`. Enter on an empty line makes no cue.
- `perform()`: `ItemGained` when `give` added an item that wasn't there. `Ending` on entering an ending. `Problem` when `persist()` fails or the error screen is shown.
- Several cues from one key stay in order, for example `Select`, `ItemGained`, `Ending`. Which one is heard is the platform's policy (below).

**API:** a non-allocating drain, alongside `needsRender()`:

```cpp
// Game: cues produced since the last call, oldest first. Copies at most
// `capacity` into `out` and returns how many; the rest stay queued.
std::size_t takeCues(Cue* out, std::size_t capacity);
```

Inside `Impl`: a fixed ring of 16. When it is full, a new cue is dropped and counted. A platform that never drains loses nothing that matters. This adds a mutating method to the facade, so it needs the coordinator's agreement (`docs/architecture.md`, ownership).

**Accessibility rules:**

- A cue never carries information that the screen doesn't show. Each one above goes with a screen change, a selection change or a message.
- When content-authored cues come, the validator requires visible `text` on the same action.
- Sound can be turned off, and the default level is quiet.

### The synthesis: `CueVoice`

- **Where:** in the engine library (`engine/include/tandem/sound.hpp`), separate from `Game`, which knows nothing about it. As the engine renders pixels so that the simulator matches the device (ADR-0002), it renders cue samples so that the simulator *sounds* like the device. It calls no audio API. This is a coordinator decision; the alternative is a separate `sound/` library, which needs its own CMake and PlatformIO plumbing.
- **Interface:** `CueVoice(sampleRate)`, `start(Cue)` and `std::size_t render(std::int16_t* out, std::size_t n)`, which writes mono samples, zeros after the end, and returns how many were non-silent. Plus `active()` and `setLevel(0..3)`. Level 0 is mute: `start()` does nothing.
- **Policy:** a cue preempts the current one if its priority is the same or higher. The priorities are Problem > Ending > Accepted = Rejected > ItemGained > Select = Back > Move > Keystroke > Reveal. A lower one is dropped. So `Select, ItemGained, Ending` from one key plays the ending cue.
- **Sound recipes:** integer-only: a phase-accumulator square or triangle wave, a 16-bit LFSR for noise with a fixed seed per cue, and attack-decay envelopes with a ramp at both ends against clicks. Each cue is at most 500 ms. Illustrative only: Reveal is a 4 ms noise tick, Move a 10 ms blip, Accepted a rising three-note figure, Rejected two low notes. The owner tunes the recipes by ear.
- **Determinism:** the same samples on every compiler and target. There is no floating point, no `rand()` and no clock. CPU about 25–50 cycles per sample [I].

### Headless capture

`tandem-headless play` adds `"cues": [{"step": 3, "cue": "select"}, ...]` to its JSON, with the same step numbers as `--screenshots-dir`. That is an added field, so `"version": 1` stays. Tests run key scripts on the example adventure and compare cue lists exactly. An optional `cues --wav-dir <dir>` command writes each cue as a WAV, so the owner can audition sounds without the simulator, and golden-hash tests can use the same output.

### Simulator audio

- At start-up, `SDL_InitSubSystem(SDL_INIT_AUDIO)` and one 48 kHz signed 16-bit stereo device. Each view has its own `CueVoice`: the left player in the left channel, the right player in the right.
- On every frame, the main thread renders the elapsed number of samples and calls `SDL_QueueAudio`, keeping at most about 60 ms queued. There is no audio callback, so there are no locks and no second thread touching game state.
- Options: `--sound off|quiet|normal`. If SDL audio fails to open, the simulator prints one line on stderr and runs silently.
- **Tests:** the frame-to-sample scheduling is a pure function with unit tests. A smoke run uses `SDL_AUDIODRIVER=dummy`, which works on the development Mac with sdl2-compat 2.32.74 on SDL3 3.4.20, and paces in real time (0.1 s of audio drained in about 100 ms) [V, probe]. The `disk` driver also works, but SDL3 resamples to the disk device's 44.1 kHz [V, probe]. It is good for "something was played", not for comparing samples. Sample-exact tests belong to `CueVoice`.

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

## Prototype plan (issue #4)

| Step | Area | Effort [I] |
|---|---|---|
| `tandem/cue.hpp`, the ring, `takeCues()`, the emission points, and tests: per-cue key scripts, rate limit, overflow, no allocation | engine | 0.5 day |
| `CueVoice`: recipes, priorities, levels, and tests: bounds, ramps, determinism, golden hashes per cue | engine | 0.5 day |
| `"cues"` in `play` output, CLI tests, an optional `cues --wav-dir` | headless | 0.25 day |
| SDL audio: per-view voices, panning, `--sound`, a scheduling unit test, a `dummy`-driver smoke test | simulator | 0.5 day |
| Firmware backend, diagnostics page, gates and gate-mutant builds | firmware, separate issue | 1 day + hardware session |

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
- No sound was produced or heard.

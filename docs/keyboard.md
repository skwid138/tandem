# The Cardputer ADV keyboard

What the keyboard is, what the M5Cardputer library reports, and how the firmware turns it into `tandem::KeyEvent`s ([`engine/include/tandem/input.hpp`](../engine/include/tandem/input.hpp)). Research date 2026-12-10, desk research only: **nothing here is hardware-validated yet.**

Labels: **[V]** verified against a cited primary source · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved. Sources are listed [at the end](#sources).

## Summary

- 56 keys in 4 rows of 14, read by a TCA8418 keypad-scan chip on the internal I²C bus. The original Cardputer scanned a GPIO matrix instead [V] [1][2][3].
- The M5Cardputer library reports **which keys are down**, not presses. The firmware compares successive lists to get presses and releases [V] [4].
- Every printable ASCII character can be typed with at most Shift [V] [4]. The arrows and Escape exist only in the **Fn layer** (Fn + `;` `,` `.` `/` and Fn + `` ` ``), which the library added in 1.2.0 [V] [4][5]. Outside text entry the engine also accepts the bare keys, so play never needs Fn ([below](#what-the-keys-do-in-the-game)).
- Neither the chip nor the library repeats a held key [V] [4][6]. The firmware repeats the arrows and Backspace itself.
- Two-key chords (a modifier plus a key) are safe. Chords of three or more keys may produce phantom keys, because the matrix has no diodes [I from V] [3].

## Hardware

| Item | Finding | |
|---|---|---|
| Keys | 56, laid out 4 × 14; 160 gf actuation | [V] [1] |
| Controller | TCA8418RTWR, I²C address 0x34 on the internal bus (SDA G8, SCL G9), interrupt on G11 | [V] [1][3] |
| Electrical matrix | 7 rows (ROW0–ROW6) × 8 columns (COL0–COL7) of the TCA8418; 22 Ω series resistors; 56 switches S1–S56 | [V] [3] |
| Diodes | None found on the keyboard sheet (only switches, resistors and the chip) | [I] text extraction from [3]; [HW] confirm |
| Chip FIFO | 10 events (presses and releases), "overflow wrap capability" | [V] [6] |
| Debounce | keypad: the columns are scanned every 25 ms, and a key needs two scans (§8.6.2.15); the 50 µs figure is for GPIO inputs | [V] [6] |
| Original Cardputer | 74HC138 decoder driven from G8, G9, G11, read on G13, G15, G3, G4, G5, G6, G7 | [V] [1][4] |

The original's scan pins (G3–G7) are the Cap LoRa-1262's pins on the ADV, and G8/G9/G11 are the ADV's I²C bus and keyboard interrupt. Firmware written only for the original Cardputer therefore drives the ADV's I²C lines as push-pull outputs; use ADV-aware builds only [V] [2] (cardputer-lab hardware reference).

The library maps the chip's (row, column) to the printed 4 × 14 grid as: printed column = 2 × chip row + (chip column > 3 ? 1 : 0), printed row = chip column mod 4 [V] [4] (`TCA8418KeyboardReader::remap`). So printed (r, c) is chip row c / 2, chip column r + 4 × (c mod 2).

## Layout

As the library's key table gives it (`_key_value_map` in `Keyboard.h`, M5Cardputer 1.2.0) [V] [4]. Each cell is base / Shift / **Fn**. The printed key legends were not checked against this table [HW].

| Row | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 | `` ` `` `~` **Esc** | `1` `!` **F1** | `2` `@` **F2** | `3` `#` **F3** | `4` `$` **F4** | `5` `%` **F5** | `6` `^` **F6** | `7` `&` **F7** | `8` `*` **F8** | `9` `(` **F9** | `0` `)` **F10** | `-` `_` **F11** | `=` `+` **F12** | Backspace **Del** |
| 1 | Tab | `q` `Q` | `w` `W` | `e` `E` | `r` `R` | `t` `T` | `y` `Y` | `u` `U` | `i` `I` | `o` `O` | `p` `P` | `[` `{` | `]` `}` | `\` `\|` |
| 2 | **Fn** | **Shift** | `a` `A` | `s` `S` | `d` `D` | `f` `F` | `g` `G` | `h` `H` | `j` `J` | `k` `K` | `l` `L` | `;` `:` **Up** | `'` `"` | Enter |
| 3 | **Ctrl** | **Opt** | **Alt** | `z` `Z` | `x` `X` | `c` `C` | `v` `V` | `b` `B` | `n` `N` | `m` `M` | `,` `<` **Left** | `.` `>` **Down** | `/` `?` **Right** | Space |

- Modifiers: Fn, Shift (printed "Aa" on the original), Ctrl, Opt, Alt. There is no Caps Lock key. The library has a caps-lock flag the application sets itself (`setCapsLocked`) [V] [4].
- Electrical positions of the modifiers (chip row, column): Fn (0, 2), Shift (0, 6), Ctrl (0, 3), Opt (0, 7), Alt (1, 3) [I from the remap above].

## What the library reports

The firmware no longer uses the library's reader (see [Our own reader](#our-own-reader)); it still uses the library's key table. What the library does:

M5Cardputer 1.2.0 (commit `2d4fa66`) [V] [4]:

- `M5Cardputer.update()` calls `M5.update()`, `Keyboard.updateKeyList()` and `Keyboard.updateKeysState()`.
- **ADV reader (`TCA8418KeyboardReader`):** the INT line (G11) sets a flag in an interrupt handler. Each `update()` reads **one** event from the chip's FIFO, clears the interrupt if the FIFO is empty, and adds or removes that key in `keyList()`. Several queued events take several `update()` calls [V].
- **Original reader (`IOMatrixKeyboardReader`):** scans all 8 × 7 lines on every `update()` and rebuilds the list [V].
- **`keyList()`:** the printed (x, y) positions currently down. This is state, not events. `isChange()` only compares the list's length; `isPressed()` returns its length [V].
- **`keysState()`:** per-update flags (`tab`, `fn`, `shift`, `ctrl`, `opt`, `alt`, `del`, `enter`, `space`, `esc`, `f1`–`f12`, arrows), `word` (typed characters), `hid_keys` and `modifier_keys` [V].
  - While Fn is down, only the Fn layer is processed: Fn + a letter produces nothing, and `word` stays empty [V].
  - **Ctrl selects the Shift layer** in `word` (`ctrl || shift || capslock`), so Ctrl+a types "A" [V]. The firmware does not use `word` for this reason.
  - Opt sets `opt` but is not in `modifiers` or `modifier_keys` [V].
- **Repeat:** none. A held key stays in the list; nothing reports it again [V] [4][6].
- **Board selection:** `Keyboard.begin()` picks the reader from `M5.getBoard()`. M5Unified/M5GFX detect the ADV by an I²C acknowledge at 0x34 on G8/G9, or take a board fixed at build time (`BOARD_ID`) [V] [7]. The firmware fixes the board (see [embedded-platform.md](research/embedded-platform.md#build-configuration-findings)).

### Our own reader

Review 2 found two ways the library's ADV reader fails (C2) [I from V source; HW to observe]:

- **Lock-up.** The interrupt handler fires on a change of INT (G11). `update()` reads one event, then clears the chip's interrupt status and drops its flag only if no event is pending. An event that arrives between those steps keeps INT low without another edge, and the flag can end up clear while the chip still holds events: from then on nothing is read. The same window exists at boot, between the library's FIFO flush and attaching the interrupt, which is likely when the game starts from Launcher while a key (Enter) is being released.
- **Lost releases.** One event per `update()` means a burst of more than 10 events during blocking work (a content load, a frame push) overflows the FIFO. The chip then drops events, and a lost release leaves Fn or Shift "held" or an arrow repeating forever.

The firmware therefore starts M5Cardputer without its keyboard (`M5Cardputer.begin(cfg, false)`) and reads the TCA8418 itself ([`tca8418.cpp`](../firmware/cardputer/src/tca8418.cpp), [`keyboard.cpp`](../firmware/cardputer/src/keyboard.cpp)):

- **Setup:** ROW0–6 and COL0–7 as the keypad (the same 7 × 8 matrix as the library), FIFO emptied, interrupt status cleared.
- **Every loop pass (about every 5 ms):** read the interrupt status and the event count over I²C, pop that many events (the whole FIFO), then clear exactly the status bits that were set. It never depends on INT edges, so it cannot lock up.
- **Decoding:** key number `row * 10 + column + 1`, bit 7 = pressed, mapped to the printed grid with the library's formula; the key's codes come from the library's table (`getKeyValue`). Tested on the host for all 56 keys.
- **Overflow:** a poll counts an overflow when the chip raises OVR_FLOW_INT *or* its FIFO is full (10 events).
  - **Why the full FIFO counts too:** the datasheet's overflow erratum (SCPS215G §8.6.4.1) can be read as raising the flag only when CFG enables it [?; HW]. The firmware never writes CFG, because CFG survives a software reset of the ESP32 and the next app would inherit it: the chip's registers initialize at power-on (§8.4.1) or through its RESET pin (Pin Functions; §6.7), which the firmware doesn't drive (how the ADV wires it is [?]). Had the firmware enabled the overflow interrupt, M5Cardputer's reader, for one, would then see INT held low after an overflow [I].
  - **CFG is inherited, not set:** the firmware runs with whatever CFG it finds. After power-on that is 0 (every register defaults to 0, §8.6.2; §8.4.1) [V]. After a software reset (`esp_restart()`, or a start from Launcher) it is whatever the app before left there, unless the board resets the chip with the ESP32 [I from §8.4.1; RESET wiring ?; HW]. Launcher 3.0.0's ADV keyboard and M5Cardputer 1.2.0's reader add only the key and GPI interrupt enables (CFG bits 0 and 1, through Adafruit_TCA8418's `enableInterrupts()`, which keeps the bits already set), which leaves the order below unaffected [V] [4] [9] [10]. Another app could set more: the same library offers `enableMatrixOverflow()`, which sets OVR_FLOW_M [V] [10]. Which CFG the device actually starts with is not observed [HW].
  - **What happens:** once the batch is applied, every key counts as released (the translator forgets held modifiers and stops any repeat). The release comes after the batch because, with OVR_FLOW_M = 0, the chip keeps the oldest events and loses the newest (§8.3.1.4, Table 6), so a press in the batch may have lost its release. A key still held counts again from its next press.
  - **If OVR_FLOW_M were 1** (left by another app, or set by a later change here): the chip loses the oldest events instead (Table 6), so the batch follows the loss. With the release still after the batch, nothing stays latched after the poll, but the batch's own keys can be read with a stale modifier, and a key pressed in it and still held is forgotten [I]. Firmware that sets OVR_FLOW_M itself must move the release back before the batch. That includes enabling the overflow interrupt, which per the erratum needs OVR_FLOW_M = 1 as well as OVR_FLOW_IEN (§8.6.4.1); whether the flag itself needs both is the [?] above.
  - **The cost:** exactly ten events with none lost also count as an overflow. Nothing stays latched, but a key still physically held is forgotten: with Shift held, the next letter comes out lower case until Shift is pressed again. The diagnostics counter and the serial line `[tandem] keyboard FIFO overflowed; all keys released` count these batches too. And if the chip raises the flag, a loss just after a full poll's status read is counted again by the next poll, which then also forgets the keys pressed in its own batch [I].
  - **Known residual risk** [I; HW]: if the chip raises no flag (the erratum reading), the count reads 9, and two more events arrive before the first pop (a window of about 0.1–0.3 ms), one event can be lost undetected; a lost modifier release then stays latched until that key is tapped. The keypad is scanned every 25 ms (§8.6.2.15), so keys that change in the same scan, such as two keys released together, plausibly reach the FIFO back to back [I]. If the chip does raise the flag, a loss in that window is seen one poll late: that poll's events can be read with a stale modifier before every key is released. Enabling the flag through CFG wouldn't simply close the window, because it needs OVR_FLOW_M = 1 (above), and the firmware deliberately writes no CFG. How closely the chip spaces the events of one scan is not measured.
  - **I²C failures during a drain** [I; HW]: a failed KEY_EVENT_A read may still have popped its event on the chip, and the reader can't tell. After a failed pop the poll's release covers only the events read. If the FIFO had overflowed, the rest is read on the next poll, after the status write cleared the flag, and doesn't count as an overflow, so a lost release among them can leave a modifier latched. The stuck-interrupt recovery releases every key only after 500 ms of failures. Treating a failed pop as a possible loss is a follow-up (#35); how often the internal bus fails is not measured.
- **Recovery:** if INT stays low (or I²C keeps failing) for 500 ms while polls find nothing, the chip is set up again. The chip pulls INT low only for interrupts that CFG enables (§8.6.2.1, §8.6.2.2), so with CFG = 0 the INT half acts only if G11 reads low for another reason: it is read without the ESP32's internal pull-up, and the board's pull-up is [?]. After a start from Launcher, which enables the key interrupt, the chip can pull it low [V: §8.6.2.1, sources 9 and 10; I].
- **Cost:** two or three I²C register reads per pass, about 0.2 ms at 400 kHz [I].

The diagnostics build shows the number of overflows and recoveries [HW].

### Versions

| Library version | ADV keyboard | Fn layer (arrows, Esc, Del, F-keys) | In the PlatformIO registry |
|---|---|---|---|
| ≤ 1.0.3 | no | no | yes |
| 1.1.0, 1.1.1 | yes (TCA8418 reader) | no | yes (1.1.1 is the newest there) |
| 1.2.0 (2026-06-08, `2d4fa66`) | yes | yes | **no**: its `library.json` still says 1.1.1, so the firmware pins it by commit |

[V] [4][5]; registry state from `pio pkg show m5stack/M5Cardputer` on 2026-12-10.

## Mapping to `tandem::KeyEvent`

Implemented in [`firmware/cardputer/src/key_translator.cpp`](../firmware/cardputer/src/key_translator.cpp) and tested on the host (`firmware/cardputer/host-tests`). The reader above delivers each press and release from the chip; the translator gets the key's three codes from the library's table.

| Keys | `KeyEvent` | Notes |
|---|---|---|
| printable key | `Character` with the base character | |
| Shift + printable key | `Character` with the Shift-layer character | all 95 printable ASCII characters are reachable (tested) |
| Space | `Character ' '` | |
| Enter | `Enter` | also with Shift |
| Backspace | `Backspace` | repeats while held |
| Tab | `Tab` | |
| Fn + `;` / `.` / `,` / `/` | `Up` / `Down` / `Left` / `Right` | repeat while held |
| Fn + `` ` `` | `Escape` | |
| Fn + Backspace (Delete), Fn + number row (F1–F12), Fn + anything else | nothing | `tandem::Key` has no Delete or function keys |
| Ctrl, Alt or Opt + any key | nothing | reserved, so a chord never types by accident |
| a modifier alone | nothing | |

**Repeat:** the arrows and Backspace repeat after 450 ms, then every 70 ms, until released or until a modifier changes. Characters, Enter and Tab never repeat. A late poll gets one repeat, not a burst. These timings are provisional [HW].

**Polling:** the firmware polls every 5 ms between frames and drains the whole FIFO each time. A full-frame redraw takes about 13 ms (see [embedded-platform.md](research/embedded-platform.md#display)). The chip queues 10 events, about five keystrokes, so typing during a redraw is not lost. Only a long blocking step (a content load) with fast typing can overflow it, and then every key counts as released rather than stuck [I; HW: the soak test in the validation plan].

## What the keys do in the game

The engine owns every binding (`engine/src/keys.cpp`, at `12ff054`); the firmware only delivers the events above. Since review round 1 the engine accepts the bare keys printed with arrows and "esc", so nothing in play needs Fn [V, `keys.cpp`]:

| Key on the Cardputer | Outside text entry | In text entry (a prompt) |
|---|---|---|
| `` ` `` | Back / Escape: opens the in-game menu from a scene or an ending, closes menus and screens | types `` ` `` |
| Fn + `` ` `` | Back / Escape | cancels the prompt |
| `;` and `.` (Fn: Up and Down) | move up and down; scroll | type `;` and `.` (Fn + them: Up, Down) |
| `,` and `/` (Fn: Left and Right) | page up and page down | type `,` and `/` (Fn + them: page up, page down) |
| `1`–`9` | pick that entry | type the digit |
| Enter | confirm; on the error screen, try again | try the answer; with nothing typed, go back to the actions (the bare `` ` `` types here) |
| Backspace | back | erase a character |
| `i` / `I` | inventory | type the letter |
| any other printable key | nothing | types it |

**Library** (the device's first screen: every adventure on the card): `1`–`9`, or `;` `.` and Enter, choose an adventure; its role selection follows, where Escape goes back to the library. Entries that can't be played are dimmed with the reason, "(can't be loaded)" or "(same id as …)"; choosing one shows its error.

**Error screen** (content that doesn't load, a card the game can't reach, an empty or missing adventures folder): Enter tries again. The firmware remounts the SD card first, so a file fixed on a computer or a card put back is picked up without restarting. A failed attempt says "Still failing after 1 retry." (and counts on). `;` `.` scroll a long error. Escape opens the menu (Back; for a saves error, Use the save that can still be read when the other save file can be read, and Restart this role; Choose another adventure), so a broken adventure is never a dead end. Use the save that can still be read asks first, and says it may go back to an earlier point ("Enter: use that save  Esc: back"). The footer says `Enter: try again  Esc: menu  ;/.`. A single-adventure build without the library shows `Fix it, then Enter: try again  ;/.` and offers the menu only for a saves error.

**In-game menu** (Escape from a scene or an ending): Continue, Restart this role, Choose another role, and Choose another adventure ([architecture](architecture.md) has when each appears). Restart asks for confirmation ("Enter: start over  Esc: keep playing"); the device needs no reset key. The engine shows "Saving failed! Progress may be lost." in the footer if a save could not be written.

**The firmware's own screens** follow the same rule as the engine's. "No SD card", shown before the game exists, is an error: **Enter** tries again (and remounts the card), like the engine's error screen. The notices "The game restarted …" (after a crash, watchdog or brownout reset) and the diagnostics build's "Press any key to start" are messages: any key goes on, like the engine's "Any key: continue". So Enter always means "try again", and any key only ever dismisses a message.

The proposals of the first round of this document (bare arrows and Escape, Backspace as back, number keys) were adopted in that form. Tab is still unbound.

## What a real keyboard makes possible

- **Typed answers without a menu.** Prompts can ask for words, codes, names or short phrases, including punctuation. A player can be told something by the other player and type it exactly, which suits the cooperative design.
- **Codes read aloud.** One player reads digits, a word or a pattern of symbols; the other types it. Every printable ASCII symbol is on the keyboard.
- **Letter shortcuts** for frequent actions outside text entry (`i` already opens the inventory), since letters cost no modifier.
- **Fast menus.** The number row selects directly (1–9); no cursor movement is needed.
- Not recommended: anything that needs holding three keys at once (phantom keys), timing-based input (5 ms polling, no repeat from hardware), or Caps Lock semantics.

## Limitations and open items

- Physical legends vs the library table, including which keys carry printed arrows and "esc"/"del" [HW].
- Ghosting with three-key chords; whether the ADV matrix really has no diodes [HW].
- Repeat timings, and whether 5 ms polling feels immediate [HW].
- FIFO overflow if the game blocks for long with keys being pressed: detected (by the flag or a full FIFO), and every key counts as released after the batch; how often it happens, whether the chip raises the flag with CFG = 0, and which CFG the device starts with (after power-on, and after Launcher) are not measured [HW].
- The recovery line `[tandem] keyboard controller set up again (INT stuck or I2C failing)` has been logged on the device: 8 times in one run of the TOML image, 5 of them within 3 s of a boot that followed a USB reset. Nobody noticed a missed or delayed key. Which half of the recovery fired, and why, is not known [HW; ?].
- The polled reader is new code on a chip nobody here has observed: the lock-up and the lost releases are inferred from the library's source, and the fix is tested against a fake chip only [HW: Stage 3 soak].
- The firmware supports only the ADV: it fixes the board at build time. On an original Cardputer it would use the wrong keyboard reader [I].

## Sources

Accessed 2026-12-10.

1. M5Stack docs, Cardputer-Adv (K132-Adv): keyboard 56 keys (4 × 14), TCA8418RTWR, SDA G8, SCL G9, INT G11; comparison table (74HC138 on Cardputer and v1.1). https://docs.m5stack.com/en/core/Cardputer-Adv
2. cardputer-lab, `docs/hardware/cardputer-adv-cap-lora-1262.md` (pin map; original vs ADV; research date 2026-11-30). Local reference, read only.
3. Cardputer-Adv schematic v1.0 (2025-06-20), `Sch_M5CardputerAdv_v1.0_2025_06_20_17_19_58.pdf`, SHA-256 `9553f5ee22b6e5f29a385388192e42c5ff76f16281b6f7ea9418f7b62a2d48b0`. https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1178/Sch_M5CardputerAdv_v1.0_2025_06_20_17_19_58.pdf. Text extracted with a stdlib PDF stream reader (no rendering), so absence of parts is [I].
4. m5stack/M5Cardputer tag 1.2.0, commit `2d4fa6646e4e5b47e0af96214b003aa7b15b8d81` (2026-06-08): `src/utility/Keyboard/{Keyboard.h,Keyboard.cpp,Keyboard_def.h}`, `KeyboardReader/{TCA8418.cpp,IOMatrix.h,IOMatrix.cpp}`, `Adafruit_TCA8418/Adafruit_TCA8418.cpp`. https://github.com/m5stack/M5Cardputer/tree/1.2.0
5. m5stack/M5Cardputer compare 1.1.1...1.2.0 (PR #15, "Add Fn layer"). https://github.com/m5stack/M5Cardputer/compare/1.1.1...1.2.0
6. Texas Instruments, TCA8418 product page and datasheet (Rev. G, 2018-06-25): 10-event FIFO; keypad scan every 25 ms (§8.6.2.15). https://www.ti.com/product/TCA8418
7. m5stack/M5GFX 0.3.1 (`504242a`), `src/board_detect/m5/esp32s3.inl` (`cardputer_family_detector_t`); m5stack/M5Unified 0.3.1 (`fb20bf9`), `src/M5Unified.hpp` (`BOARD_ID`). https://github.com/m5stack/M5GFX/tree/0.3.1, https://github.com/m5stack/M5Unified/tree/0.3.1
8. M5Stack docs, M5Cardputer keyboard API (no repeat or legend information). https://docs.m5stack.com/en/arduino/m5cardputer/keyboard
9. bmorcelli/Launcher tag 3.0.0, commit `4b06de691df15b0fe6a9f09f56d1d107bbf32b12` (2026-11-06): `boards/m5stack-cardputer/interface.cpp` (the ADV keyboard: `begin`, `matrix(7, 8)`, `flush`, `enableInterrupts`) and `boards/m5stack-cardputer/platformio.ini` (`adafruit/Adafruit TCA8418 @ ^1.0.1`). https://github.com/bmorcelli/Launcher/tree/3.0.0 (accessed 2026-12-20)
10. adafruit/Adafruit_TCA8418 tag 1.0.2, commit `df1319acbe1f250b74d155c3535c177a20854030` (2023-11-22): `begin()` and `matrix()` write no CFG; `enableInterrupts()` sets GPI_IEN and KE_IEN; `enableMatrixOverflow()` sets OVR_FLOW_M. https://github.com/adafruit/Adafruit_TCA8418/tree/1.0.2 (accessed 2026-12-20)

# Architecture

## Shape

```text
            content/*.toml (SD card or host directory)
                        │ Storage::read
                        ▼
 ┌──────────────────────────────────────────────────┐
 │ engine/  (portable C++17, no exceptions)         │
 │   content model + TOML loader                    │
 │   rules: conditions, actions, prompts, endings   │
 │   state: scene, flags, inventory; save slots     │
 │   UI: screens, text layout, typewriter, font     │
 │   walkthrough runner (tests)                     │
 │   facade: tandem::Game                           │
 └──────────────────────────────────────────────────┘
   ▲ KeyEvent, tick(ms)          │ Framebuffer (RGB565 240×135)
   │                             ▼
 platform backends: present frames, deliver keys, provide Storage
   platform/host/      HostStorage (std::filesystem), PNG writing, key scripts
   platform/headless/  CLI: walkthroughs, key scripts, screenshots (tests, CI)
   platform/desktop/   SDL2 simulator: two views side by side
   firmware/cardputer/ PlatformIO firmware: M5 libraries, SD, keyboard, display
```

The engine knows nothing about SDL, Arduino, M5Stack, MeshCore, radios or Launcher. The facade in [`engine/include/tandem/game.hpp`](../engine/include/tandem/game.hpp) and the three interfaces beside it (`Framebuffer`, `KeyEvent`, `Storage`) are the whole contract between the engine and a platform ([ADR-0002](adr/0002-engine-owned-framebuffer.md)).

`Storage` has one optional hook, `refresh()`, with a default that does nothing and succeeds. The engine calls it just before it reads its storage again at the player's request (Enter on the error screen, or `Game::reloadContent()`): once per request, on the content storage and then on the saves storage (once if both are one object), never by itself or in a loop. After a save failed, the engine also calls it on the saves storage once before the next save attempt (the player's next state-changing action), so a card put back mid-game takes saves again; the saves storage must therefore be able to remount on its own. A backend on removable media re-establishes access there: a card pulled and put back leaves a stale mount, so the firmware remounts the SD card. It returns false while the medium is unavailable; the engine then reads nothing and stays on the error screen. It must not create, change or delete any file.

## Constraints the engine keeps

- **C++17, no exceptions, no RTTI needed.** The engine library is built with `-fno-exceptions -Werror` on the desktop, so code that wouldn't build for the device fails early.
- **Memory:** the target has about 320 KB of usable internal RAM and no PSRAM [S, to measure: [HW]]. Allocate at load time. Don't allocate per frame or per key. Keep the parsed content compact: copy what is needed out of the toml++ tree, then drop the tree.
- **Failure:** never crash on bad content or a bad save. Show an error screen with the file and the problem, and let the player try again with one key, so a fixed file or a re-inserted card needs no restart.
- **A failed load never costs progress:** loading writes no save, a failed load or retry keeps the progress held in memory for the next attempt, and once the content loads the role resumes from its newest save. A save slot whose read fails (an I/O failure, not bad bytes) may hold the newest progress: if no other slot is valid, the role waits on the error screen until it can be read, rather than starting fresh and saving over it within two moves. Beside a valid slot it is ignored as before (ADR-0004), which risks at most the one save it may hold. So that a damaged save file can't lock a role out for good, that error screen's Escape opens the menu, whose Restart this role (after its confirmation) writes the fresh state over both slots; if those writes fail too, the error says the card has a problem and names the file. Nothing overwrites such a slot without that confirmed choice.
- **Determinism:** no wall-clock time and no randomness in game rules. Animations advance only by `tick(ms)`, so tests are exact.

## Screens (key bindings provisional until the keyboard is verified)

The layout is a title bar, 11 body rows of 39 columns (X.org misc-fixed 6×10), a 2 px scroll bar and a footer of key hints. Every binding and its hint live in `engine/src/keys.cpp`. `Game::screenText()` returns the rows exactly as drawn, for tests and the headless runner.

| Screen | Purpose |
|---|---|
| Title / role selection | the adventure title and each role's name and description; pick a role (skipped when the platform fixes the role) |
| Scene | title bar; scene text and details, revealed by the typewriter and scrollable; a footer with key hints |
| Actions | the visible actions, numbered; pick one with its number or move and confirm |
| Prompt | the prompt text and a one-line input; Enter submits, Escape cancels |
| Message | the result text of an action; any key continues |
| Inventory | items carried and their descriptions |
| Ending | the ending scene; the role's story is over |
| Error | what failed to load and where; Enter tries again (refreshing the storage first), and a failed attempt says how many have failed. When the saves can't be read, Escape opens the menu (Continue, Restart this role) |

The interaction principles are fixed even though the exact keys are not:
- Any key finishes a typewriter reveal at once. That key does nothing else.
- Number keys pick actions directly.
- Outside text entry, letter keys can be shortcuts. In text entry, every printable key types.
- Every key binding lives in one table in the engine. A platform only translates its physical keys into `KeyEvent`s.

## Sound cues

Sound is optional and never the only signal. The engine expresses what happened as a neutral **cue** (`tandem/cue.hpp`: reveal, keystroke, move, select, back, accepted, rejected, ending, problem), each going with something the screen shows. `Game` queues cues in a fixed 16-entry ring and a platform drains them with `Game::takeCues()` after `handleKey()` and `tick()`, as it checks `needsRender()`; a platform without sound ignores them. As with frames ([ADR-0002](adr/0002-engine-owned-framebuffer.md)), the engine also renders the sounds: `CueVoice` (`tandem/sound.hpp`) turns a cue into 16-bit PCM with integer arithmetic only, so every platform plays the same samples, and host tests pin them. The engine never calls an audio API. The headless runner reports cues in its JSON, `tandem-cues` writes them as WAV files, and the simulator plays them on request (`--sound`, F10). The firmware has no sound yet. Research, design and the device plan: [docs/research/audio.md](research/audio.md).

## Ownership while work runs in parallel

| Path | Owner |
|---|---|
| `engine/**` | engine-core work |
| `platform/host/**`, `platform/headless/**`, `platform/desktop/**` | simulator work (`HostStorage` already exists) |
| `tools/validate/**` | validator work |
| `firmware/**`, `engine/library.json`, `docs/keyboard.md`, `docs/research/embedded-*` | embedded work |
| root `CMakeLists.txt`, `docs/` (other files), `content/example/**`, `README.md`, `CLAUDE.md`, `CONTEXT.md` | coordinator |

Changes outside your area go to the coordinator as a request, not as an edit. The facade's existing signatures don't change without the coordinator. New read-only inspection methods are fine.

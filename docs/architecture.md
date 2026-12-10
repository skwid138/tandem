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

## Constraints the engine keeps

- **C++17, no exceptions, no RTTI needed.** The engine library is built with `-fno-exceptions -Werror` on the desktop, so code that wouldn't build for the device fails early.
- **Memory:** the target has about 320 KB of usable internal RAM and no PSRAM [S, to measure: [HW]]. Allocate at load time. Don't allocate per frame or per key. Keep the parsed content compact: copy what is needed out of the toml++ tree, then drop the tree.
- **Failure:** never crash on bad content or a bad save. Show an error screen with the file and the problem.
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
| Error | what failed to load and where |

The interaction principles are fixed even though the exact keys are not:
- Any key finishes a typewriter reveal at once. That key does nothing else.
- Number keys pick actions directly.
- Outside text entry, letter keys can be shortcuts. In text entry, every printable key types.
- Every key binding lives in one table in the engine. A platform only translates its physical keys into `KeyEvent`s.

## Ownership while work runs in parallel

| Path | Owner |
|---|---|
| `engine/**` | engine-core work |
| `platform/host/**`, `platform/headless/**`, `platform/desktop/**` | simulator work (`HostStorage` already exists) |
| `tools/validate/**` | validator work |
| `firmware/**`, `engine/library.json`, `docs/keyboard.md`, `docs/research/embedded-*` | embedded work |
| root `CMakeLists.txt`, `docs/` (other files), `content/example/**`, `README.md`, `CLAUDE.md`, `CONTEXT.md` | coordinator |

Changes outside your area go to the coordinator as a request, not as an edit. The facade's existing signatures don't change without the coordinator. New read-only inspection methods are fine.

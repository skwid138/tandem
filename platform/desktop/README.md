# tandem-sim

The desktop simulator: two independent games side by side in one window, one per player, each showing the exact 240 × 135 frame the Cardputer would show, at an integer scale. The two games share nothing, just like two devices; the players cooperate by talking.

A simulator run is evidence about the engine and the content, never about the device: keyboard feel, display colours, timing and SD-card behaviour need the hardware.

## Build

SDL2 is the only extra dependency. On macOS it comes from Homebrew's `sdl2-compat` (or `sdl2`); on Debian or Ubuntu from `libsdl2-dev`. Build with the rest of the project (see the top-level [README](../../README.md)); the binary is `build/platform/desktop/tandem-sim`. Configure with `-DTANDEM_BUILD_SIMULATOR=OFF` to skip it.

## Run

From the repository root, so the defaults (`content`, `saves`, `out`) resolve there:

```sh
build/platform/desktop/tandem-sim
build/platform/desktop/tandem-sim --roles archivist,gardener
build/platform/desktop/tandem-sim --role gardener --scale 4
build/platform/desktop/tandem-sim --content private/adventures --adventure mygame --saves private/saves
build/platform/desktop/tandem-sim --library --content private/adventures --saves private/saves
```

Personal adventures live in `private/adventures/` (git-ignored), as [docs/authoring.md](../../docs/authoring.md) describes.

| Option | Default | Meaning |
|---|---|---|
| `--content <root>` | `content` | directory holding adventures |
| `--adventure <dir>` | `example` | adventure directory inside `<root>` |
| `--library` | | every adventure directory in `<root>`, on a library screen in each view; the game's keys choose the adventure and the role. Not with `--adventure`, `--role` or `--roles` |
| `--saves <dir>` | `saves` | saves root: player 1 uses `<dir>/p1`, player 2 `<dir>/p2` |
| `--screenshots-dir <dir>` | `out` | where F12 writes screenshots |
| `--scale <n>` | `3` | integer pixel scale, 1 to 8 |
| `--role <id>` | | one view only, playing `<id>`; the other player's screen is not shown |
| `--roles <left>,<right>` | | the roles of the left and right views |
| `--frames <n>` | | exit after `<n>` frames (smoke tests) |
| `--sound` | off | play the games' sounds from the start (F10 toggles them) |
| `--compiled` | off | read each role from its compiled package, as the `cardputer-d2` firmware does, compiled fresh from its TOML whenever that changes (F5, or Enter on the error screen, picks up an edit); a compile error goes to the log as the compiler reports it. A folder staged by `tandem-headless compile` plays as it is. See [content-format.md, Compiled role packages](../../docs/content-format.md#compiled-role-packages) |

Without `--role` or `--roles`, both views start on the game's role selection screen. Any option's value can also be given as `--option=value`. `saves/` and `out/` are git-ignored.

**Saves:** each view is a separate device with its own saves directory, as each Cardputer has its own SD card. Two views never share save files, even when both play the same role. Inside it, the engine keeps each role's two save slots in `<adventure id>/slot0/<role>.sav` and `slot1/<role>.sav`, so player 1's are under `<saves>/p1/<adventure id>/`. A single `--role` view is player 1, so it continues player 1's saves.

## Controls

Game keys go to the **active** view, which has the bright frame:

| Desktop key | Game key |
|---|---|
| any printable character (Shift and keyboard layout apply) | that character |
| arrow keys | Up, Down, Left, Right |
| Enter (main or keypad) | Enter |
| Backspace | Backspace |
| Escape | Escape |
| Tab | Tab |

Characters outside printable ASCII (accented letters, emoji) are ignored, because the device's keyboard and font have none. Keys held with Ctrl, Alt or Cmd never reach a game. What each key does in the game is the engine's business (see the key table in [docs/authoring.md](../../docs/authoring.md)); notably, **Escape on a scene or an ending opens the in-game menu**: Continue, Restart this role, Choose another role when the view has no fixed role, and Choose another adventure with `--library`.

Simulator controls use keys the game never sees:

| Key | Action |
|---|---|
| F1 / F2, or a click | make the left / right view active |
| F5 | reload the active view's content files, keeping its state where it still fits. On a game's error screen, Enter does the same for that view |
| Shift+F5 | reload both views' content |
| F6 | reset the active view's role: starts over and **discards its saved progress**. The log says `progress reset`, or `reset failed: old progress may return` when the fresh state couldn't be saved (or no role is loaded yet) |
| F10 | sound on or off. If audio can't start, the log says `sound unavailable: <why>` and the simulator stays silent |
| F12 | save a native 240 × 135 PNG of each view, named `<date>-<time>-<n>-<player>-<role>.png` |
| Ctrl+Q, or closing the window | quit |

On a Mac keyboard, hold fn for the F-keys unless they are set to work as standard function keys. Holding a simulator key does not repeat it.

The window title shows each player's role and which view is active. Log lines on stderr and the title quote role ids, so control and bidirectional formatting characters in them are shown as escapes (`\x1b`, `\u202e`), never raw.

## Sound

Sound is off unless `--sound` is given or F10 turns it on. Each view has its own voice playing its game's cues (`tandem/cue.hpp`) with the engine's own sounds (`CueVoice`, `tandem/sound.hpp`) at 48 kHz: the samples the planned device backend will play too (the firmware has no sound yet, see [docs/research/audio.md](../../docs/research/audio.md)). With two views, the left player is heard in the left channel and the right player in the right; a single view plays in both. Every cue goes with something on the screen, so playing without sound misses nothing. To hear each sound on its own, use `tandem-cues` ([platform/headless/README.md](../headless/README.md)). A desktop run is no evidence about the device's speaker.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | success |
| 1 | runtime failure: window, renderer or texture creation |
| 2 | usage error |
| 3 | SDL video could not start (no display or video driver) |

## Tests

`ctest` runs `tandem_sim_tests` (option parsing, key mapping, present pacing, layout math), `tandem_sim_sdl_tests` (the simulator itself under SDL's dummy video driver: view switching, the composite's pixels against each game's frame, the highlight, screenshots, quitting, the F6 log, escaped log lines, presenting only on change and the present cap, retrying from the error screen with Enter or F5 after the files are fixed, and the library), sound without an audio device (`test_sound_output.cpp`: the option, F10, how much is queued, the channels; `test_simulator_sound.cpp` under SDL's dummy audio driver: F10 on and off, cues from either view queued, a missing audio driver logged and silent), three smoke runs of the real binary (`tandem_sim_smoke_*`, with `SDL_VIDEODRIVER=dummy`, `SDL_AUDIODRIVER=dummy` and `--frames`, one with `--sound`), and its exit codes. To run a smoke test by hand without a window:

```sh
SDL_VIDEODRIVER=dummy build/platform/desktop/tandem-sim --frames 10
```

## Design

- Each frame, the simulator waits up to 16 ms for input, passes keys to the active game, and calls `Game::tick` on every game with the real elapsed milliseconds.
- **Present cap:** the window is presented only when a game's `needsRender()` is true or the highlight changed, and at most about 30 times a second: presents are at least 33 ms apart (`PresentPacer`, `present_pacer.hpp`). While the typewriter reveals text a game asks for a frame every few milliseconds; presenting each one would mirror one display push per character on the device. A game renders only when its frame is about to be presented, so its `needsRender()` stays true in between and the latest state is what is shown. When changes stop, whatever is still pending is presented as soon as the 33 ms are up; the loop sleeps exactly until then.
- Frames upload as `SDL_PIXELFORMAT_RGB565` textures, the engine's own format, so there is no conversion, and the renderer scales by whole pixels only (`SDL_RenderSetIntegerScale`), so pixels stay sharp on high-density displays.
- Pure logic lives in small units with host tests: `sim_options` (arguments, per-player saves roots, screenshot names), `key_mapping` (SDL keys to `KeyEvent`s and simulator commands), `present_pacer` (the present cap) and `view_layout` (window and view rectangles, click hit-testing). `simulator` holds the SDL code.
- **Sound** (`sound_output`): each frame, the simulator drains every game's cues (`Game::takeCues`) into its view's `CueVoice`, or drops them while sound is off. While a voice plays, it tops SDL's audio queue up to 50 ms from the main thread (`SDL_QueueAudio`), so no game state is touched from SDL's audio thread. When every voice is idle nothing is queued, so a new cue doesn't wait behind silence.

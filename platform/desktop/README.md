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
build/platform/desktop/tandem-sim --content private/content --adventure mygame --saves private/saves
```

| Option | Default | Meaning |
|---|---|---|
| `--content <root>` | `content` | directory holding adventures |
| `--adventure <dir>` | `example` | adventure directory inside `<root>` |
| `--saves <dir>` | `saves` | saves root: player 1 uses `<dir>/p1`, player 2 `<dir>/p2` |
| `--screenshots-dir <dir>` | `out` | where F12 writes screenshots |
| `--scale <n>` | `3` | integer pixel scale, 1 to 8 |
| `--role <id>` | | one view only, playing `<id>`; the other player's screen is not shown |
| `--roles <left>,<right>` | | the roles of the left and right views |
| `--frames <n>` | | exit after `<n>` frames (smoke tests) |

Without `--role` or `--roles`, both views start on the game's role selection screen. Any option's value can also be given as `--option=value`. `saves/` and `out/` are git-ignored.

**Saves:** each view is a separate device with its own saves directory, as each Cardputer has its own SD card. Two views never share save files, even when both play the same role. A single `--role` view is player 1, so it continues player 1's saves.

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

Characters outside printable ASCII (accented letters, emoji) are ignored, because the device's keyboard and font have none. Keys held with Ctrl, Alt or Cmd never reach a game.

Simulator controls use keys the game never sees:

| Key | Action |
|---|---|
| F1 / F2, or a click | make the left / right view active |
| F5 | reload the active view's content files, keeping its state where it still fits |
| Shift+F5 | reload both views' content |
| F6 | reset the active view's role: starts over and **discards its saved progress** |
| F12 | save a native 240 × 135 PNG of each view, named `<date>-<time>-<n>-<player>-<role>.png` |
| Ctrl+Q, or closing the window | quit |

On a Mac keyboard, hold fn for the F-keys unless they are set to work as standard function keys. Holding a simulator key does not repeat it.

The window title shows each player's role and which view is active.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | success |
| 1 | runtime failure: window, renderer or texture creation |
| 2 | usage error |
| 3 | SDL video could not start (no display or video driver) |

## Tests

`ctest` runs `tandem_sim_tests` (option parsing, key mapping, layout math), `tandem_sim_sdl_tests` (the simulator itself under SDL's dummy video driver: view switching, the composite's pixels against each game's frame, the highlight, screenshots, quitting, and presenting only on change), two smoke runs of the real binary (`tandem_sim_smoke_*`, with `SDL_VIDEODRIVER=dummy` and `--frames`), and its exit codes. To run a smoke test by hand without a window:

```sh
SDL_VIDEODRIVER=dummy build/platform/desktop/tandem-sim --frames 10
```

## Design

- Each frame, the simulator waits up to 16 ms for input, passes keys to the active game, calls `Game::tick` on every game with the real elapsed milliseconds, renders a game only when `Game::needsRender()` says so, and presents the window only when a game or the highlight changed.
- Frames upload as `SDL_PIXELFORMAT_RGB565` textures, the engine's own format, so there is no conversion, and the renderer scales by whole pixels only (`SDL_RenderSetIntegerScale`), so pixels stay sharp on high-density displays.
- Pure logic lives in small units with host tests: `sim_options` (arguments, per-player saves roots, screenshot names), `key_mapping` (SDL keys to `KeyEvent`s and simulator commands) and `view_layout` (window and view rectangles, click hit-testing). `simulator` holds the SDL code.

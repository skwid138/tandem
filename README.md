# Tandem

[![CI](https://github.com/skwid138/tandem/actions/workflows/ci.yml/badge.svg)](https://github.com/skwid138/tandem/actions/workflows/ci.yml) [![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

An asymmetric cooperative text-adventure engine for the M5Stack Cardputer ADV, with a desktop simulator.

Two players each play their own role on their own device. Each finds information the other needs, and they solve the adventure by talking to each other: in person, on a call or over video. The devices never communicate.

![The example adventure's two roles at their first scenes: the Archivist in the Reading Room, the Gardener in the Potting Shed](docs/images/two-roles.png)

- **Engine:** portable C++17, built without exceptions and without allocation per frame, so the same code runs on the desktop and on the device.
- **Content:** plain TOML files. Story and puzzles can be written and revised without touching code. A validator explains each mistake, and a walkthrough file proves that each role can be finished.
- **Library:** several adventures on one SD card, each role with its own saved progress.
- **Simulator:** both players side by side in one window, with live reload of the content files and optional sound cues.
- **Headless runner:** plays walkthroughs and key scripts without a window and writes screenshots, for tests and CI.
- **Firmware:** a PlatformIO build for the Cardputer ADV whose build refuses to link flash-write, NVS and SD-format code. It has not run on hardware yet.

This repository holds the engine, its tools and two neutral reference adventures: *The Two Keys* ([`content/example/`](content/example/)), where each answer is passed from one player to the other, and *The Dark Lighthouse* ([`content/lighthouse/`](content/lighthouse/)), where both answers are worked out from what both players see. Real adventures are written separately and are not part of this repository.

## Status

Early development (started 2026-12-10). Four states are kept apart: implemented, automatically validated (tests and builds), interactively tested (a person used it) and hardware-validated (on a real Cardputer ADV).

| Part | Implemented | Automatically validated | Interactively tested | Hardware-validated |
|---|---|---|---|---|
| Platform contract (`Game`, `Framebuffer`, `KeyEvent`, `Storage` with `refresh` and `listDirectories`, `screenText`, `takeCues`) | Yes | Unit tests | n/a | n/a |
| Content format v1 and reference adventures | Spec; `example` and `lighthouse` with walkthroughs | The validator passes both clean; walkthroughs of all four roles pass through the engine (CTest) | Partly: owner smoke test of `example` in the simulator (2026-12-10), not played to the end; `lighthouse` not yet played | n/a |
| Engine core: loader, rules, screens, in-game menu, typewriter, 6×10 font, saves | Yes (`engine/`) | 371 test cases. Torn-write, power-loss and verified-save tests, and a seeded model test of the save slots (safety and liveness invariants; 250 seeds in CI). Mutation check (`engine/tests/mutation_check.py`): 265 of 268 killed, 3 equivalent, covering saves, the check before every write, consent, retry, restart, the library, the saves kept for a newer version, the content seam's failure contract and the compiled role packages' reader (including names that share bytes, and its save-record bound, exactly the compiler's), identity check, compiler and authoring storage, and what leaving a role frees. Size, nesting, count and id-length limits. A toml++ hardening corpus and a fuzz smoke test. A C++20 compile guard. No allocation per frame or key | Owner smoke test through the simulator (2026-12-10): typewriter, inventory, action menu and a typed-answer puzzle | Not started (SD durability, RAM, keyboard and legibility are [HW]) |
| Error recovery ([#1](https://github.com/skwid138/tandem/issues/1)): Enter retries from the error screen after a storage refresh; a save file that can't be read holds the role, with a confirmed "Use the save that can still be read" and a confirmed Restart; so does a save from a newer version of the game, or one over the size limit, which from that error only a confirmed Restart that warns of it replaces; before each save the game checks that its save files are still the ones it loaded or wrote, and refuses otherwise (a check, not a lock: one writer per adventure and role, [ADR-0004](docs/adr/0004-save-slots.md#what-the-change-check-is-and-isnt-n4)); recovery acts only on the adventure id it was confirmed for; an empty Enter leaves a prompt | Engine, simulator, headless and firmware (the SD card is remounted) | Recovery tests with removable, faulty and swapped storage; firmware host tests for the remount and the unmounted-card guard | Not yet | Not started (a [stage](docs/hardware-validation-plan.md) is ready) |
| Adventure library ([#2](https://github.com/skwid138/tandem/issues/2)): several adventures, independent saves, duplicate ids unplayable, progress never moves to another id | Engine, `tandem-sim --library`, `tandem-headless play --library`, firmware (library mode by default) | Discovery, duplicates, broken entries, save isolation, leaving keeps progress, no per-frame allocation; mutation-checked | Not yet | Not started |
| Derived answers ([#3](https://github.com/skwid138/tandem/issues/3)): `derived_from` | Spec, validator, engine loader, `lighthouse` | Loader and validator agree; clue mutation check 44 of 45 killed, 1 equivalent, with canaries | Not yet | n/a |
| Sound cues ([#4](https://github.com/skwid138/tandem/issues/4)): nine neutral cues, each paired with something on screen | Engine cues and synthesis, headless capture, `tandem-cues` WAV audition, simulator `--sound` (F10). No sound on the device yet | Cue and sound tests (golden sample hashes); cue mutation check 36 of 39 killed, 3 equivalent | Owner smoke test of the simulator's cues on macOS (2026-12-11): they worked. Not an exhaustive audition, and nothing about the device | Not started (firmware backend deferred; [research](docs/research/audio.md)) |
| Compiled role packages (candidate, opt-in): roles compiled on the host, read on the device without parsing their TOML ([spec](docs/content-format.md#compiled-role-packages)) | Engine reader and `Game::Options::compiledRoles`; host compiler; `tandem-headless compile`, `walkthrough --compiled`, `play --compiled`; `tandem-sim --compiled`; firmware `cardputer-d2` and `cardputer-d2-diag`. The default firmware still reads TOML | The whole engine suite also runs with every role read from its package; reader robustness (every single-bit change of a package, structural refusals), determinism, compiler refusals, identical saves and resumes along every reference walkthrough, screen-by-screen comparison with the TOML; mutation-checked (D1-D46); staged packages checked against a fresh compile; roles over the TOML limits checked against the rules | Not yet | Not started (provisional 32 KB package limit [HW]) |
| Headless runner (`tandem-headless`) | Yes (`platform/headless/`) | CLI tests; walkthroughs of both adventures | n/a | n/a |
| Desktop simulator (`tandem-sim`) | Yes (`platform/desktop/`) | Unit tests; dummy-video and dummy-audio tests compare each view with its game; smoke runs | Owner smoke test on macOS (2026-12-10): launched, showed both views; typewriter, inventory, action menu and a typed answer worked. Not a full playthrough | n/a |
| Content validator (`tandem-validate`) | Yes (`tools/validate/`) | 262 pytest tests, ruff, mypy --strict (TOML 1.0), on Python 3.12, 3.13 and 3.14 | n/a | n/a |
| Cardputer firmware (`firmware/cardputer/`) | Yes: pinned PlatformIO build, app-only Launcher guest image, library mode, status lines for heap, stack, frame timing and the display's size | Byte-identical rebuilds (at `e3cae1a`: game 724,000 B, diagnostics 730,896 B, both slot 0xC0000 of the 0x200000 budget; [digests](docs/research/embedded-platform.md#sizes)). Image, slot-budget and symbol gates, each proven by a deliberately broken build. Flash and SD-format writes refused at link time. 103 host test cases. Independent firmware and session-tooling reviews ([round 3](docs/reviews/2026-12-10-round-3.md), [round 4](docs/reviews/2026-12-11-round-4.md)) | Not started | Not started ([session-1 runbook](docs/hardware-session-1.md), [validation plan](docs/hardware-validation-plan.md)) |
| Hardware session tooling ([#5](https://github.com/skwid138/tandem/issues/5)) | Read-only wrong-device gate (partition-table checksum, structure and the factory layout), a verified factory backup that every flash write requires, an SD-card erase check bound to the identified card, card manifests, a status-line summary with a session 1 verdict, a staged runbook | 67 + 79 + 37 + 21 + 35 script tests, mutation-checked; every runbook block parses in zsh and bash; setup through stage 3, and the backup's failure paths, dry-run against a fake device (2026-12-12); the erase line against a fake `diskutil` | n/a | Not started (needs the owner's approval per stage) |

A simulator run or a desktop test is evidence about the engine and the content, never about the device. CI runs the automated checks on every pull request; each job lists what it ran, and a skipped test fails it ([docs/development.md](docs/development.md)).

## Quick start

On macOS with [Homebrew](https://brew.sh), or on Debian or Ubuntu (the packages are under [Build and test](#build-and-test)):

```sh
git clone https://github.com/skwid138/tandem.git
cd tandem
cmake -S . -B build
cmake --build build -j
build/platform/desktop/tandem-sim
```

The simulator opens the example adventure with both players side by side. Pick a role in each view (F1 and F2 switch between them; on a Mac keyboard, hold fn for the F-keys), press Enter for the actions, and Ctrl+Q to quit.

Check that both roles of the example can be finished, without a window:

```sh
build/platform/headless/tandem-headless walkthrough --content content --adventure example
```

<a id="build-and-test-macos"></a>

## Build and test

Requirements: CMake 3.20 or newer, a C++17 compiler, SDL2 for the simulator, Python 3 and [uv](https://docs.astral.sh/uv/) for the content checks. Firmware builds use their own pinned PlatformIO toolchain ([firmware/cardputer/README.md](firmware/cardputer/README.md)); nothing else is needed on the desktop.

- **macOS:** Xcode Command Line Tools (Apple clang), then `brew install cmake sdl2-compat uv`. On the development Mac, SDL2 is Homebrew's `sdl2-compat` (2.32.74, on SDL3 3.4.20) [V, 2026-12-10].
- **Debian or Ubuntu:** `sudo apt-get install build-essential cmake libsdl2-dev python3`, and uv from [its installer](https://docs.astral.sh/uv/getting-started/installation/).

```sh
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

- `-DTANDEM_BUILD_SIMULATOR=OFF` builds without SDL2.
- Without `uv`, CMake prints `uv not found: the content validation test is not registered` and CTest runs without that test. CI treats a missing test as a failure; locally, check the CMake output.
- macOS's `make` 3.81 judges file freshness to the second. An edit saved within a second of the previous build can be missed. If a result looks stale, build again from clean (`rm -rf build`). The mutation scripts don't rely on timestamps: they delete the mutated file's objects before each build and check the restored tree at the end.

CI runs these steps with GCC on Ubuntu 26.04 and with Apple clang on macOS 26, plus a sanitizer build, the firmware host tests and the validator on Python 3.12 to 3.14. [docs/development.md](docs/development.md) has each job's local commands and the exact check names.

## Playing in the simulator

![The Archivist reads a word in a botany book; the Gardener types it into the lock](docs/images/passing-a-clue.png)

Each view is a separate device with its own saves. Game keys go to the active view, the one with the bright frame.

| Key | Does |
|---|---|
| F1, F2 or a click | make the left or right view active |
| Enter | open the actions; confirm |
| 1–9 | pick that action (or role) |
| Up and Down | move or scroll |
| `i` | inventory |
| Esc | back; on a scene, the in-game menu |
| F5 | reload the active view's content files, keeping its progress |
| F6 | start the active view's role over (discards its saved progress) |
| F12 | save a 240 × 135 screenshot of each view to `out/` |
| Ctrl+Q | quit |

The game keys are provisional until the Cardputer keyboard is verified. Every option and control: [platform/desktop/README.md](platform/desktop/README.md).

## Writing an adventure

An adventure is a directory of TOML files: `adventure.toml` (title and roles), one file per role (scenes, items and actions) and an optional `walkthrough.toml`. The co-op comes from clues: the answer to one role's prompt appears in the other role's text, or is worked out from what both players see (a derived answer, `derived_from`).

1. Copy `content/example/` to `private/adventures/<name>/` and change its `id` and `title`. `private/` is git-ignored, so personal adventures never reach Git.
2. Check it: `uv run --project tools/validate tandem-validate --format text private/adventures/<name>`
3. Play it: `build/platform/desktop/tandem-sim --content private/adventures --adventure <name> --saves private/saves`
4. Lock in the solution with a walkthrough: `build/platform/headless/tandem-headless walkthrough --content private/adventures --adventure <name>`

The step-by-step guide, including writing with an AI assistant and a playtest checklist, is [docs/authoring.md](docs/authoring.md). The format itself is [docs/content-format.md](docs/content-format.md).

## How it fits together

```text
content/*.toml --> engine (portable C++17) --> 240 x 135 RGB565 frame
                     ^ keys, tick(ms)              | presented by
                     +---- platform backends: simulator, headless runner, firmware
```

The engine knows nothing about SDL, Arduino or the device. `tandem::Game` and three small interfaces (`Framebuffer`, `KeyEvent`, `Storage`) are the whole contract with a platform. Details: [docs/architecture.md](docs/architecture.md) and the decisions in [docs/adr/](docs/adr/).

```text
engine/       portable engine: include/tandem (public contract), src, tests
platform/     host storage, headless runner, SDL2 desktop simulator
firmware/     Cardputer firmware (PlatformIO)
content/      example/ and lighthouse/: the reference adventures (neutral placeholder content)
tools/        validate/: Python content validator
third_party/  vendored, pinned single-header libraries (see PROVENANCE.md)
docs/         architecture, content format, development and CI, ADRs, research, hardware validation
private/      git-ignored: personal content and assets (README only is tracked)
```

## Firmware

The Cardputer ADV firmware is a thin backend over the same engine: it presents the frame, reads the keyboard, and reads content and keeps saves on the SD card. It builds and passes its automated gates; **it has not been tested on a device**. Start with [firmware/cardputer/README.md](firmware/cardputer/README.md), then the [hardware validation plan](docs/hardware-validation-plan.md) and what a Launcher install needs ([docs/deployment.md](docs/deployment.md)). Building never touches a device; writing firmware to one is an owner action.

## Roadmap

The [open issues](https://github.com/skwid138/tandem/issues) are the roadmap. Under way:

- [#1](https://github.com/skwid138/tandem/issues/1) Content error recovery: retry from the error screen
- [#2](https://github.com/skwid138/tandem/issues/2) Multiple adventures: library selection and independent saves
- [#4](https://github.com/skwid138/tandem/issues/4) Optional audio cues: research and a minimal prototype
- [#5](https://github.com/skwid138/tandem/issues/5) Initial hardware validation, and [#7](https://github.com/skwid138/tandem/issues/7) deployment as a Launcher guest beside MeshCore

Planned after the first release: [#15](https://github.com/skwid138/tandem/issues/15) a clearer, stronger confirmation for Restart when the card's saves changed. Done: [#3](https://github.com/skwid138/tandem/issues/3) derived answers (closed 2026-12-12).

## Contributing

Contributions are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) first: tests come first, commits follow Conventional Commits, and tracked content stays neutral. Report security issues privately, as [SECURITY.md](SECURITY.md) describes. AI agents working in this repository follow [CLAUDE.md](CLAUDE.md).

## Documentation

- [docs/authoring.md](docs/authoring.md): writing, validating, playing and playtesting, step by step
- [docs/content-format.md](docs/content-format.md): the content format
- [docs/architecture.md](docs/architecture.md): modules, contract and constraints
- [docs/development.md](docs/development.md): CI, its check names, and running each check locally
- [docs/deployment.md](docs/deployment.md): what the firmware must do as a Launcher guest
- [docs/keyboard.md](docs/keyboard.md): the Cardputer ADV keyboard and the key mapping
- [docs/reviews/](docs/reviews/): independent review records and their outcomes
- [docs/adr/](docs/adr/): decisions
- [engine/font/PROVENANCE.md](engine/font/PROVENANCE.md): the bundled font (X.org misc-fixed 6×10, public domain)
- [CONTEXT.md](CONTEXT.md): glossary

## Relationship to cardputer-lab

[cardputer-lab](https://github.com/skwid138/cardputer-lab) is the maintainer's lab for firmware management, MeshCore and the Cardputer ecosystem. This engine's firmware is standalone. Running it beside MeshCore under Launcher is that lab's concern. This repository states what such a deployment needs ([ADR-0001](docs/adr/0001-separate-game-repository.md)).

## License

MIT, for the original code and the neutral example content ([LICENSE](LICENSE)). Third-party code keeps its own license and attribution:

- Vendored: toml++ and doctest (MIT, [third_party/PROVENANCE.md](third_party/PROVENANCE.md)), and the X.org misc-fixed 6×10 font (public domain, [engine/font/PROVENANCE.md](engine/font/PROVENANCE.md)).
- Not vendored: the simulator links the system's SDL2 (zlib license). The firmware build downloads its pinned PlatformIO platform, framework and libraries ([firmware/cardputer/platformio.ini](firmware/cardputer/platformio.ini)), each under its own license; none of them is in this repository.

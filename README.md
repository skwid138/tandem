# Tandem

An asymmetric cooperative adventure engine and game for the M5Stack Cardputer ADV. Two players each play their own role on their own device. Each finds information the other needs, and they solve the game by talking to each other: in person, on a call, or over video. The devices never communicate.

The engine is portable C++17. Content is plain TOML files, so story and puzzles can be written and revised without touching code. A desktop simulator shows both players side by side.

## Status

Early development (started 2026-12-10). Four states are kept apart: implemented, automatically validated (tests and builds), interactively tested (a person used it) and hardware-validated (on a real Cardputer ADV).

| Part | Implemented | Automatically validated | Interactively tested | Hardware-validated |
|---|---|---|---|---|
| Platform contract (`Game`, `Framebuffer`, `KeyEvent`, `Storage`, `screenText`) | Yes | Unit tests | n/a | n/a |
| Content format v1 and example adventure | Spec, example and walkthrough | The validator passes it clean; walkthroughs of both roles pass through the engine (CTest) | Partly: owner smoke test in the simulator (2026-12-10), example not played to the end | n/a |
| Engine core: loader, rules, screens, in-game menu, typewriter, 6×10 font, saves | Yes (`engine/`) | 142 test cases. Torn-write, power-loss and verified-save tests. The mutation check (`engine/tests/mutation_check.py`) kills 33 of 34 mutants; one is equivalent. Size, nesting and count limits. A toml++ hardening corpus and a fuzz smoke test. A C++20 compile guard. No allocation per frame or key | Owner smoke test through the simulator (2026-12-10): typewriter, inventory, action menu and a typed-answer puzzle | Not started (SD durability, RAM, keyboard and legibility are [HW]) |
| Headless runner (`tandem-headless`) | Yes (`platform/headless/`) | CLI tests; walkthrough on the example | n/a | n/a |
| Desktop simulator (`tandem-sim`) | Yes (`platform/desktop/`) | Unit tests; dummy-video tests compare each view's pixels with its game; smoke runs | Owner smoke test on macOS (2026-12-10): launched, showed both views; typewriter, inventory, action menu and a typed answer worked. Not a full playthrough | n/a |
| Content validator (`tandem-validate`) | Yes (`tools/validate/`) | 194 pytest tests, ruff, mypy --strict (Python 3.12–3.14, TOML 1.0) | n/a | n/a |
| Cardputer firmware (`firmware/cardputer/`) | Yes: pinned PlatformIO build, app-only Launcher guest image | Byte-identical rebuilds (706,784 B; slot 0xB0000 of 0x200000). Image, slot-budget and symbol gates, each proven by a deliberately broken build that is rejected. Flash and SD-format writes refused at link time. Its own keyboard reader. 55 host test cases. Two independent firmware reviews ([round 2](docs/reviews/2026-12-10-round-2-firmware.md)) | Not started | Not started ([hardware validation plan](docs/hardware-validation-plan.md)) |

To write and playtest content, see [docs/authoring.md](docs/authoring.md).

## Build and test (macOS)

Requirements: CMake ≥ 3.20, a C++17 compiler (Apple clang), and SDL2 for the simulator. On the development Mac, SDL2 comes from Homebrew's `sdl2-compat` (2.32.74, on SDL3 3.4.20) [V, 2026-12-10]. Nothing else is needed on the desktop. Firmware builds use a pinned PlatformIO toolchain; see [firmware/cardputer/README.md](firmware/cardputer/README.md).

```sh
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Set `-DTANDEM_BUILD_SIMULATOR=OFF` to build without SDL2. The content validation test needs `uv` and is skipped without it.

macOS's `make` 3.81 judges file freshness to the second. An edit saved within a second of the previous build can be missed. If a result looks stale, build again from clean (`rm -rf build`); the engine's mutation script does this for every mutant.

## Layout

```text
engine/       portable engine: include/tandem (public contract), src, tests
platform/     host storage, headless runner, SDL2 desktop simulator
firmware/     Cardputer firmware (PlatformIO)
content/      example/: the reference adventure (neutral placeholder content)
tools/        validate/: Python content validator
third_party/  vendored, pinned single-header libraries (see PROVENANCE.md)
docs/         architecture, content format, ADRs, research, hardware validation
private/      git-ignored: personal content and assets (README only is tracked)
```

## Documentation

- [docs/content-format.md](docs/content-format.md): how to write an adventure
- [docs/authoring.md](docs/authoring.md): writing, validating, playing and playtesting, step by step
- [docs/deployment.md](docs/deployment.md): what the firmware must do as a Launcher guest
- [docs/keyboard.md](docs/keyboard.md): the Cardputer ADV keyboard and the key mapping
- [docs/reviews/](docs/reviews/): independent review records and their outcomes
- [engine/font/PROVENANCE.md](engine/font/PROVENANCE.md): the bundled font (X.org misc-fixed 6×10, public domain)
- [docs/architecture.md](docs/architecture.md): modules, contract and constraints
- [docs/adr/](docs/adr/): decisions
- [CONTEXT.md](CONTEXT.md): glossary
- [CLAUDE.md](CLAUDE.md): working agreement for agents and humans

## Relationship to cardputer-lab

[cardputer-lab](https://github.com/skwid138/cardputer-lab) is the owner's lab for firmware management, MeshCore and the Cardputer ecosystem. This game is standalone firmware. Running it beside MeshCore under Launcher is that lab's concern. This repository states what such a deployment needs ([ADR-0001](docs/adr/0001-separate-game-repository.md)).

## License

MIT, for the original code and the neutral example content ([LICENSE](LICENSE)). Vendored third-party code keeps its own license and attribution: toml++ and doctest (MIT, [third_party/PROVENANCE.md](third_party/PROVENANCE.md)) and the X.org misc-fixed 6×10 font (public domain, [engine/font/PROVENANCE.md](engine/font/PROVENANCE.md)).

# Architecture

## Shape

```text
            content/*.toml (SD card or host directory)
                        │ Storage::read
                        ▼
 ┌──────────────────────────────────────────────────┐
 │ engine/  (portable C++17, no exceptions)         │
 │   content model + TOML loader; package reader    │
 │   rules: conditions, actions, prompts, endings   │
 │   state: scene, flags, inventory; save slots     │
 │   UI: screens, text layout, typewriter, font     │
 │   walkthrough runner (tests)                     │
 │   facade: tandem::Game                           │
 └──────────────────────────────────────────────────┘
   ▲ KeyEvent, tick(ms)          │ Framebuffer (RGB565 240×135)
   │                             ▼
 platform backends: present frames, deliver keys, provide Storage
   platform/host/      HostStorage (std::filesystem), PNG writing, key scripts;
                       the package compiler (host only)
   platform/headless/  CLI: walkthroughs, key scripts, screenshots, compile (tests, CI)
   platform/desktop/   SDL2 simulator: two views side by side
   firmware/cardputer/ PlatformIO firmware: M5 libraries, SD, keyboard, display
```

The engine knows nothing about SDL, Arduino, M5Stack, MeshCore, radios or Launcher. The facade in [`engine/include/tandem/game.hpp`](../engine/include/tandem/game.hpp) and the three interfaces beside it (`Framebuffer`, `KeyEvent`, `Storage`) are the whole contract between the engine and a platform ([ADR-0002](adr/0002-engine-owned-framebuffer.md)).

`Storage` has one optional hook, `refresh()`, with a default that does nothing and succeeds. The engine calls it just before it reads its storage again at the player's request (Enter on the error screen, or `Game::reloadContent()`): once per request, on the content storage and then on the saves storage (once if both are one object), never by itself or in a loop. After a save failed, the engine also calls it on the saves storage once before the next save attempt (the player's next state-changing action), so a card put back mid-game takes saves again; the saves storage must therefore be able to remount on its own. A backend on removable media re-establishes access there: a card pulled and put back leaves a stale mount, so the firmware remounts the SD card. It returns false while the medium is unavailable; the engine then reads nothing and stays on the error screen. It must not create, change or delete any file.

## Content seam (candidate)

How `Game` and the rules read a role's content, whatever holds it (`engine/src/role_source.hpp`). Two sources hold it: the TOML model (`ModelSource`, the default) and a compiled package (`ImageSource`, with `Game::Options::compiledRoles`; see [Compiled role packages](#compiled-role-packages-candidate)). Each plugs in without a change to `Game`'s rules or the saves. Internal: the facade and `Storage` are unchanged.

- **Global data is always resident:** scene ids, items, flag names and the start, which saves, resume, the inventory and the rules need at any time (`RoleSource`).
- **Scenes only through a lease:** `SceneLease` holds one scene resident and is reference-counted, so the scene being played, an action's source while its result message shows (after a move the message is the source's title and text), and a destination acquired before an action commits can overlap. Two leases suffice for every transition; a restart releases the message's source first.
- **Acquire before commit:** a move's destination, a restart's start scene and the scene a role resumes in are acquired before any effect, save or slot write. If an acquire fails, nothing has changed: the role stops on the error screen with its progress in memory, as a failed reload does, and Enter carries on from it. The one exception, unchanged: a restart confirmed from the error screen writes the start state while the content isn't loaded.
- **Representation-neutral views:** the rules take `SceneRef`, `ActionRef`, `ConditionList` and `IndexList`, valid while the lease is held. Errors name the file the source reads (`<dir>/<file>: <problem>`).
- **A reload lets the content go before it reads anything again,** so the old model and a fresh parse are never resident together.
- With the TOML model or a package an acquire can't fail (both hold the whole role), so play is as before. `engine/tests/test_content_seam.cpp` exercises the failure contract through a test-only stand-in source (`detail::setRoleSourceWrapperForTests`, compiled only into a desktop build with its tests, never into the firmware), and the mutation check covers its guards (CS1-CS11).

## Compiled role packages (candidate)

An opt-in alternative to parsing a role's TOML on the device, for content too large to parse in the device's memory: [content-format.md, Compiled role packages](content-format.md#compiled-role-packages) for authors, and this for the code. Implemented and automatically validated; not hardware-validated [HW].

- **Host compiler** (`platform/host/package_writer.*`, library `tandem_package_tools`): loads a role with the engine's own loader, serializes the model, then reads the package back through the device's reader and compares every field the rules and the screens read with the model. It refuses what the device would refuse (the size limit, the display budgets, every structural check) and a role whose largest save record could exceed 4,096 bytes. Deterministic: string pools in first-use order, no time or paths. `CompilingStorage` answers a `.tpk` read by compiling the TOML beside it, fresh whenever the TOML changes, never from an older package (the simulator, `tandem-headless play --compiled`, the tests). A compile reads each source once (`ReadOnce`), so the SHA-256s `compile` reports are of the bytes it compiled. Host only: the firmware never links it.
- **Reader** (`engine/src/package.*`): `WholeImage` checks a whole package before any of it is used, and its views point into the one buffer. `ImageSource` serves the seam from it. A refused package keeps no memory. The mutation check covers the reader's guards, the identity check and the compiler's refusals (D1-D46). The reader bounds what a small package could make the engine copy or allocate: names may share bytes, so their count (at most a compiled role's values), their total length (at most a compiled role's file) and the largest save record its actions could make (the compiler's bound exactly: the record's fixed lines, both ids, the longest scene id, every flag set and item given) are checked, and the scenes must tile the file. One whole package per loaded role is resident: its cost on the device is one contiguous block of its size (plus at most 6 KB while it is checked), instead of a parse that needs several times the TOML's size [HW: the heap's largest free block after the card is mounted and after play decides whether 32 KB fits; to be measured on the device].
- **Choice at run time:** `Game::Options::compiledRoles`. The engine always contains the reader, and the firmware sets the option only in its `cardputer-d2` and `cardputer-d2-diag` envs (`TANDEM_COMPILED_ROLES`), so the default firmware reads TOML and carries the reader as unused code. `adventure.toml` stays TOML in both.
- **Identity:** a package names the adventure id, role id and start scene it was compiled for; the reader refuses one for another role, so a misplaced package can't play under the wrong saves. It doesn't tie a package to its TOML: a package compiled before an edit plays the older content, and resuming a newer save there follows ADR-0004's rule for content that changed (content-format.md says how to stage). The compiler refuses two roles whose packages would share a name on the card, and the host finds a role's package through `adventure.toml` (`roleForPackage`), as the device does.
- **Saves are representation-independent** (ADR-0004 names everything by id), so the two builds write the same bytes and resume each other's saves. The test suite runs twice, the second time with every role read from a package compiled from its TOML (`TANDEM_ROLE_SOURCE=package`, CTest `tandem_engine_tests_packages`), and `tandem-headless walkthrough --compiled` compares the two through `Game` screen by screen and save by save (`platform/host/source_comparison.*`), and a role over the TOML path's limits against the rules alone.

## Adventure library (issue #2)

One firmware can offer every adventure on the card; each adventure and role keeps its own saves.

- **Contract, additive:**
  - `Storage::listDirectories(path, maxEntries)` returns the names of the directories directly inside `path` (`""` is the root), or `Missing`, `TooMany` or `Failed`. Its default returns `Failed`, so existing backends compile and behave as before.
  - `Game::Options::library` (default false) turns the library on. `adventureDir` is then unused, and `roleId`, if set, applies to whichever adventure is chosen.
  - `GameSnapshot` gains `adventureDir` and the screen name `"library"`.
  - A game without `library` offers no library. One change reaches single-adventure games too: leaving a role whose latest progress can't be saved asks first (below), where it used to drop that progress silently.
- **Discovery:**
  - The library lists the content root and skips hidden names (starting with `.`).
  - It reads each remaining directory's `adventure.toml` with the ordinary loader, under its size and value limits; it never reads a role file. It keeps only the directory, `id` and `title`, then drops the parsed file.
  - The order is by directory name (byte order), whatever order the medium lists them in.
  - More than 16 directories is an error, not an arbitrary subset. Hidden ones don't count, up to 8 of them (the listing asks for at most 24 names).
  - A directory whose `adventure.toml` doesn't load stays listed, marked as unplayable. Choosing it shows its error screen, and Enter retries as usual.
- **Saves stay apart:**
  - Saves are kept under the adventure's `id` (ADR-0004), so two directories with the same `id` would share them. Every directory with a duplicated `id` is unplayable: all of them, not all but the first, so adding a copy can never hand an existing adventure's saves to another directory.
  - The check runs on every load in library mode (a choice, a retry, a reload), against a fresh scan of the card, not the list on screen: a copy made while the list was shown is seen. If the card can't be scanned, nothing plays.
  - A directory whose `adventure.toml` parses but fails later checks (a title too long, a typo in a key) still reserves its `id`, so a twin that is broken today can't free the id for the other. The residual: a file that doesn't parse at all (a syntax error) or can't be read reserves nothing.
  - An `id` is an identifier (`[a-z][a-z0-9_]*`) of at most 32 characters, so it can never be a reserved name such as the firmware diagnostics' `_diag` folder or a hidden one. Role ids have the same cap: both name save files and go into every save record.
- **Screens and menu:**
  - A **library** screen lists the titles, numbered; unplayable entries are dimmed with the reason. Choosing one opens the adventure's role selection (or its fixed role), where each role resumes its own saves.
  - In library mode the in-game menu adds **Choose another adventure**. The error screen's Escape opens the menu too (Back; for a saves error, Use the save that can still be read when one save file can't be read and the other can, and Restart this role; Choose another adventure), so a broken adventure is never a dead end.
  - Leaving a role or an adventure keeps its progress, which is on the card after every state change. If the last save failed, leaving first tries to save once more (refreshing the storage), from the error screen too, where it saves the progress held in memory. If that fails as well, the menu says why (the saves can't be written or read, or the adventure records more than a save can hold) and asks "Leave without it? It will be lost." (Enter: leave anyway, Escape: stay). A card that won't take saves can't trap the player, and nothing is dropped without that choice.
- **RAM:**
  - The listing holds at most 24 names. The library keeps at most 16 entries, each with its directory name (up to 255 bytes, the FAT and POSIX limit), its `id` (up to 32), its title (up to 38) and a display line: under 16 KB in the worst case (a test measures it), a few hundred bytes for ordinary names.
  - The scan parses one `adventure.toml` at a time, the same peak as loading one adventure today.
  - Nothing is allocated per frame or key; scanning allocates like loading.
- **Platforms:**
  - The simulator gains `--library`; the headless runner's `play` gains `--library`. Existing options and commands are unchanged.
  - The firmware implements `listDirectories` (opendir/readdir on the SD card) and starts in library mode on `/tandem/adventures` (`afa6cc3`) [V: code and host tests]; not validated on the device [HW].

## Constraints the engine keeps

- **C++17, no exceptions, no RTTI needed.** The engine library is built with `-fno-exceptions -Werror` on the desktop, so code that wouldn't build for the device fails early.
- **Memory:** the target has no PSRAM [S]. About 230–280 KB of heap is estimated to be free once the firmware has allocated the 64,800-byte frame ([embedded-platform.md, Resource budget](research/embedded-platform.md#resource-budget)) [I, to measure: [HW]]. Allocate at load time. Don't allocate per frame or per key. Leaving a role frees what was made for it: its state, what its save slots keep of it, the questions that let the player leave or play on from a save that can be read, its id, and progress held only in memory (#31; tests count the live allocations through both exits, in both role sources, after a save and a resume, and with the unsaved-progress question declined and then confirmed). On the device most of these were allocated after the role's content loaded, so kept, they could split the free memory the next role needs in one piece [I; whether it steadies the largest free block is [HW]]. Two kinds of buffer outlive a role by design: the error screen's texts, until the next error replaces them, and the screen's rows and actions, which keep the capacity of the longest screen shown (grown once, never per frame). Keep the parsed content compact: copy what is needed out of the toml++ tree, then drop the tree.
- **Failure:** never crash on bad content or a bad save. Show an error screen with the file and the problem, and let the player try again with one key, so a fixed file or a re-inserted card needs no restart.
- **A failed load never costs progress:** loading writes no save, a failed load or retry keeps the progress held in memory for the next attempt, and once the content loads the role resumes from its newest save. Progress belongs to one adventure id and role id: if a reload finds the adventure's id changed, the role starts from the new id's own saves as if just chosen, the progress stays under the old id, and any that couldn't be saved is dropped with a notice (ADR-0004, review round 4). A save slot whose read fails (an I/O failure, not bad bytes) may hold the newest progress, so the role waits on the error screen until it can be read, rather than starting fresh, or playing on from an older slot, and saving over it. When the other slot holds a valid record, the menu offers Use the save that can still be read: after a confirmation naming the file and saying it may go back to an earlier point, the role plays on from that record and its next save replaces the file that can't be read, if the slots are still as the confirmation named them (ADR-0004, review rounds 4 and 5). So that a damaged save file can't lock a role out for good, that error screen's Escape opens the menu, whose Restart this role (after its confirmation) writes the fresh state over both slots and reads them back, the save that can still be read last. It is done only when nothing old can outrank the fresh state; otherwise the error says the card has a problem, names the file, and says what the saves hold now. Every confirmed Restart writes over whatever the slots hold, so it is also the way out of saves that changed (ADR-0004, review round 5). Nothing overwrites such a slot without that confirmed choice. A save file this version can't read but a newer one may have written (a record of a later save format, or a file over the size limit, which isn't read) holds the role the same way, even beside a valid record; the error says a newer version of the game may be needed, Use the save that can still be read isn't offered, and from that error only a confirmed Restart this role, whose confirmation says so, replaces it; a restart that finds such a file it didn't warn of writes nothing. A Restart in play still writes over whatever the slots hold (ADR-0004, amendment of 2026-12-13). And before every save the slots are read again: unless they still hold what the game loaded or last saved, nothing is written, so a different card, a restored backup or another copy of the game that saved to the same folder is detected and not written over (ADR-0004, review round 4). This is a check made just before each write, not a lock: one copy of the game writes one adventure's role at a time, and a write between the check and the save, a card swapped during a save, FAT damage or a controller cache aren't covered (ADR-0004, closeout N4).
- **Determinism:** no wall-clock time and no randomness in game rules. Animations advance only by `tick(ms)`, so tests are exact.

## Screens (key bindings provisional until the keyboard is verified)

The layout is a title bar, 11 body rows of 39 columns (X.org misc-fixed 6×10), a 2 px scroll bar and a footer of key hints. Every binding and its hint live in `engine/src/keys.cpp`. `Game::screenText()` returns the rows exactly as drawn, for tests and the headless runner.

| Screen | Purpose |
|---|---|
| Library | with `Options::library`: every adventure directory by name, numbered; unplayable ones dimmed with the reason. Pick one to open its role selection |
| Title / role selection | the adventure title and each role's name and description; pick a role (skipped when the platform fixes the role). In the library, Escape goes back to it |
| Scene | title bar; scene text and details, revealed by the typewriter and scrollable; a footer with key hints |
| Actions | the visible actions, numbered; pick one with its number or move and confirm |
| Prompt | the prompt text and a one-line input; Enter tries the answer. Enter on an empty answer goes back, like Escape: on the Cardputer the bare `` ` `` types here, so this is the way out any keyboard has |
| Message | the result text of an action; any key continues. If the action's save failed, the footer says so at once |
| Inventory | items carried and their descriptions |
| Ending | the ending scene; the role's story is over |
| Error | what failed to load and where; Enter tries again (refreshing the storage first), and a failed attempt says how many have failed. When the saves can't be read, or in the library, Escape opens the menu (Back; Use the save that can still be read, when one save can't be read but the other can; Restart this role for the saves; Choose another adventure in the library) |
| Menu | Escape from a scene or an ending: Continue, Restart this role, Choose another role (when the role isn't fixed), Choose another adventure (in the library). Opened from the error screen, Continue reads Back and the restart's confirmation offers "Esc: back"; Use the save that can still be read asks first too ("Enter: use that save  Esc: back"). Leaving a role whose last save failed tries to save once more; if that fails, it asks before leaving without the unsaved progress |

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

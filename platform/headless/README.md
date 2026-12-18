# tandem-headless

The headless runner: plays an adventure without a window, for tests and CI. It runs walkthroughs through the real engine, drives a game with a key script, writes 240 × 135 PNG screenshots of the exact frames the device would show, and compiles roles to the packages the compiled-content firmware reads.

Build it with the rest of the project (see the top-level [README](../../README.md)); the binary is `build/platform/headless/tandem-headless`. It needs nothing beyond the engine.

## Commands

```text
tandem-headless walkthrough --content <root> --adventure <dir> [--role <id>]
                            [--compiled [--packages <root>]]
tandem-headless play --content <root> (--adventure <dir> --role <id> | --library)
                     [--compiled] [--saves <dir>]
                     [--keys <script> | --keys-file <path>]
                     [--screenshot <out.png>] [--screenshots-dir <dir>]
tandem-headless compile --content <root> --adventure <dir> --out <root>
tandem-headless -h | --help
```

- **`walkthrough`** plays `<dir>/walkthrough.toml` for one role, or for every role in `<dir>/adventure.toml` in file order, and reports each result. The engine lists the roles (`tandem::adventureRoleIds`); the runner never parses content itself. A role without a section in `walkthrough.toml` (or with no `walkthrough.toml` at all) is **skipped**: it reports `"skipped": true` with the engine's message, and that is not a failure. Walkthroughs use no saves.
- **`play`** starts one role, feeds it a key script and reports the final game snapshot (`tandem::GameSnapshot`). Without `--saves`, saves go to a temporary directory that is removed afterwards, so every run starts fresh; with it, saves land in `<saves>/<adventure id>/slot0/` and `slot1/`. `--screenshots-dir` writes `step-0000.png` before the first step and `step-NNNN.png` after each step. `--screenshot` writes the final frame. With `--library` instead of `--adventure` and `--role`, the game starts on the library of every adventure in `<root>` and the key script chooses both (for example `--keys type:11`, the first adventure's first role); the JSON then says `"library": true` instead of naming the adventure. The snapshot's `adventureDir` names the adventure being played.

- **`compile`** compiles every role of `<dir>` to its package and stages `<out>/<dir>` for the card of the compiled-content firmware (`cardputer-d2`): `adventure.toml` as it is and one `<stem>.tpk` per role, no role TOML and no walkthrough. All roles or nothing: a role that doesn't compile is a soft failure naming it, and nothing is written; a file that can't be written removes the folder again (exit 5). Each source is read once, so the reported SHA-256s are of the bytes compiled. Two roles whose packages would share a name on the card (names differing only by case, or `story` and `story.toml`) are refused. `<out>/<dir>` must not exist (a usage error otherwise), so a staged folder is never mixed with an older one. The report lists each role's TOML and package (bytes and SHA-256), the package's global section and largest scene, its scene, item and flag counts, and its worst-case save record, plus the SHA-256 of `adventure.toml` and the package limit. The same content always gives the same bytes; record the commit the compiler was built from beside the report. See [content-format.md, Compiled role packages](../../docs/content-format.md#compiled-role-packages).
- **`--compiled`**: `play` reads each role from its package, compiled fresh from its TOML on every read (a folder staged by `compile`, with no role TOML, is read as it is); when the game ends on its error screen because a role didn't compile, the report adds `"compileError"`. `walkthrough --compiled` runs the engine's walkthrough under the compiler's limits, and also plays each role's walkthrough through the game twice, from the TOML and from the package, with the same keys in lockstep: the screens must match on every screen passed, the save files after every step, the package must be where the rules are after every step, and resumes of the saves along the way must match. A role over the TOML path's limits, which only its package plays, is played from its package against the rules alone (`"packageOnly": true`). Each role's entry gains `"compiled": { "passed", "skipped", "packageOnly", "stepsRun", "savesCompared", "resumesCompared", "message" }`, and a failed comparison fails the run. With `--packages <root>` it compares the packages staged in `<root>` instead of fresh ones, after checking that each is byte for byte what the TOML compiles to now: the report adds `"stagedAdventureToml"` and, per role, `"staged"` (`same`, `differs` or `missing`), and anything but `same` fails the run with "compile again".

Any option's value can also be given as `--option=value`.

## Key scripts

Whitespace-separated words, parsed by `platform/host/key_script.hpp`:

| Word | Meaning |
|---|---|
| `enter` `esc` `up` `down` `left` `right` `tab` `bksp` | one named key (`escape` and `backspace` also work) |
| `space` | a space character |
| `type:<text>` | each character of `<text>`, one step per character |
| `wait:<ms>` | advance the game clock by `<ms>` milliseconds (`Game::tick`), one step |
| `# ...` | a comment to the end of the line, where a word would start |

Double quotes group a word that contains spaces: `"type:two words"` and `type:"two words"` are the same. Inside quotes, `\"` is a quote and `\\` a backslash. Typed text must be printable ASCII. A malformed script is a usage error that names its line and column.

The runner never advances the clock by itself, so runs are exact: add a `wait:` where an animation such as the typewriter reveal should finish. Any key finishes a reveal and does nothing else, so a key pressed mid-reveal is spent on that.

Enter on the engine's error screen tries again: the engine reads the content again, so a script can't fix a file mid-run, and an unchanged problem stays on the error screen (exit code 1).

Escape on a scene or an ending opens the in-game menu (Continue, Restart this role, and Choose another role when the role wasn't fixed); the snapshot's `screen` is then `"menu"`. For example, `--keys 'wait:60000 esc'` ends on the menu.

## Output and exit codes

Once the arguments are valid, the runner prints one JSON object on stdout with `"version": 1`, including on failure (with an `"error"` field). Logs and errors go to stderr.

**Cues.** `play`'s report ends with `"cues"`: the game's sound cues (`tandem/cue.hpp`), drained after the start (step 0) and after each step, in the order the engine made them, for example `{ "step": 2, "cue": "select" }`. The names are `reveal`, `keystroke`, `move`, `select`, `back`, `accepted`, `rejected`, `ending` and `problem`. No audio is produced; tests compare these lists exactly. The field was added within `"version": 1`, because it only adds to the report. Messages quote content (role ids, labels, the engine's errors), so control characters, invalid UTF-8 and bidirectional formatting characters in them are printed as escapes (`\x1b`, `\u202e`), never raw; JSON strings are escaped as JSON.

| Code | Meaning |
|---|---|
| 0 | no walkthrough or comparison failed (passed and skipped roles), `play` ended on a non-error screen, or `compile` staged every role |
| 1 | soft failure: a walkthrough or a comparison failed, `play` ended on the engine's error screen, a role didn't compile, or the engine could not load the adventure to list its roles |
| 2 | usage error, including a malformed key script and an existing `compile` output (no JSON) |
| 3 | missing dependency: reserved by the convention, never used (the runner has none) |
| 5 | I/O failure: the content root or the key file is unreadable, a screenshot could not be written, or `compile` could not write its output |

## Examples

Run from the repository root (`zsh`-safe):

```sh
build/platform/headless/tandem-headless walkthrough --content content --adventure example
build/platform/headless/tandem-headless walkthrough --content content --adventure example --role gardener
build/platform/headless/tandem-headless play --content content --adventure example --role archivist --keys 'wait:5000 enter' --screenshots-dir out/archivist
build/platform/headless/tandem-headless play --content private/adventures --adventure mygame --role gardener --keys-file private/gardener.keys --screenshot out/gardener.png
build/platform/headless/tandem-headless compile --content content --adventure example --out out/staged
build/platform/headless/tandem-headless walkthrough --content content --adventure example --compiled --packages out/staged
```

`walkthrough` prints, for example:

```json
{
  "version": 1,
  "command": "walkthrough",
  "adventure": "example",
  "ok": true,
  "roles": [
    { "role": "archivist", "passed": true, "skipped": false, "stepsRun": 8, "message": "" },
    { "role": "gardener", "passed": true, "skipped": false, "stepsRun": 7, "message": "" }
  ]
}
```

(The runner itself prints each object member on its own line.)

## Listening to the cue sounds: `tandem-cues`

`build/platform/headless/tandem-cues --out-dir out/cues` writes each cue's sound as `out/cues/<cue>.wav` (16-bit mono, 48 kHz): exactly the samples the simulator plays (`CueVoice`, `engine/include/tandem/sound.hpp`). `--level quiet|normal|loud` and `--rate <hz>` (8000–96000) change the defaults. Its JSON report gives each cue's length and the FNV-1a hash of its samples; at the defaults these are the hashes `engine/tests/test_sound.cpp` pins. To change a sound, edit its recipe in `engine/src/sound.cpp`, listen again, and update its hash in the test. Exit codes: 0, 2 (usage), 5 (a file couldn't be written). `.wav` files are git-ignored.

## Tests

`ctest` runs the in-process CLI tests (`tandem_headless_tests`: passed, failed and skipped roles, the menu, a retry on the error screen, the library, I/O failures, escaping, the reported cues, `compile` and `--compiled`), `tandem-cues` (`test_cue_audition.cpp`, `tandem_cues_*`), end-to-end checks of the real binary's exit codes (`tandem_headless_cli_*`), and `tandem_headless_walkthrough_example`, which plays the reference adventure for both roles, including its `hidden` and `wrong` steps.

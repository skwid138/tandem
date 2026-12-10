# tandem-headless

The headless runner: plays an adventure without a window, for tests and CI. It runs walkthroughs through the real engine, drives a game with a key script, and writes 240 × 135 PNG screenshots of the exact frames the device would show.

Build it with the rest of the project (see the top-level [README](../../README.md)); the binary is `build/platform/headless/tandem-headless`. It needs nothing beyond the engine.

## Commands

```text
tandem-headless walkthrough --content <root> --adventure <dir> [--role <id>]
tandem-headless play --content <root> --adventure <dir> --role <id>
                     [--saves <dir>] [--keys <script> | --keys-file <path>]
                     [--screenshot <out.png>] [--screenshots-dir <dir>]
tandem-headless -h | --help
```

- **`walkthrough`** plays `<dir>/walkthrough.toml` for one role, or for every role listed in `<dir>/adventure.toml` in file order, and reports each result. It uses no saves.
- **`play`** starts one role, feeds it a key script and reports the final game snapshot (`tandem::GameSnapshot`). Without `--saves`, saves go to a temporary directory that is removed afterwards, so every run starts fresh. `--screenshots-dir` writes `step-0000.png` before the first step and `step-NNNN.png` after each step. `--screenshot` writes the final frame.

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

The runner never advances the clock by itself, so runs are exact: add a `wait:` where an animation such as the typewriter reveal should finish.

## Output and exit codes

Once the arguments are valid, the runner prints one JSON object on stdout with `"version": 1`, including on failure (with an `"error"` field). Logs and errors go to stderr.

| Code | Meaning |
|---|---|
| 0 | every walkthrough passed, or `play` ended on a non-error screen |
| 1 | soft failure: a walkthrough failed, `play` ended on the engine's error screen, or `adventure.toml` does not parse or lists no roles |
| 2 | usage error, including a malformed key script (no JSON) |
| 3 | missing dependency: reserved by the convention, never used (the runner has none) |
| 5 | I/O failure: the content root, `adventure.toml` or the key file is unreadable, or a screenshot could not be written |

## Examples

Run from the repository root (`zsh`-safe):

```sh
build/platform/headless/tandem-headless walkthrough --content content --adventure example
build/platform/headless/tandem-headless walkthrough --content content --adventure example --role gardener
build/platform/headless/tandem-headless play --content content --adventure example --role archivist --keys 'wait:5000 type:1 enter' --screenshots-dir out/archivist
build/platform/headless/tandem-headless play --content content --adventure example --role gardener --keys-file private/gardener.keys --screenshot out/gardener.png
```

`walkthrough` prints, for example:

```json
{
  "version": 1,
  "command": "walkthrough",
  "adventure": "example",
  "ok": true,
  "roles": [
    { "role": "archivist", "passed": true, "stepsRun": 6, "message": "" },
    { "role": "gardener", "passed": true, "stepsRun": 6, "message": "" }
  ]
}
```

(The runner itself prints each object member on its own line.)

## Tests

`ctest` runs the in-process CLI tests (`tandem_headless_tests`), end-to-end checks of the real binary's exit codes (`tandem_headless_cli_*`), and `tandem_headless_walkthrough_example`, which plays the reference adventure for both roles. That last one fails until the engine core replaces the placeholder `Game` (it then reports `engine not implemented yet` for each role and exits 1).

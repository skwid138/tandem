# tandem-validate

Structural validator for tandem-adventure content. It checks an adventure directory against
[`docs/content-format.md`](../../docs/content-format.md) (the spec) and explains each mistake in
plain language.

**Structural validation is not playtesting.** It finds typos, broken references, impossible
answers and unreachable scenes. It does not play the game. Whether a role's solution actually
works with the engine's rules is tested by the engine's walkthrough runner. Whether the puzzles are
fair, clear and fun is tested by people.

## Install and run

Requires [uv](https://docs.astral.sh/uv/) and Python 3.12 to 3.14 (not 3.15: see "TOML 1.0 only" below). The runtime uses only the
standard library (`tomllib`); pytest, ruff and mypy are development tools in the project's own
environment, with versions pinned in `uv.lock`.

```sh
cd tools/validate
uv sync
uv run tandem-validate ../../content/example
uv run tandem-validate ../../content/example --format text
```

Checks for the project itself:

```sh
cd tools/validate
uv run pytest
uv run ruff check .
uv run ruff format --check .
uv run mypy
```

## Command line

```text
tandem-validate [-h] [--format {json,text}] ADVENTURE_DIR
```

| Exit code | Meaning |
|---|---|
| 0 | valid (warnings are allowed) |
| 1 | content invalid: at least one error |
| 2 | usage error |
| 5 | I/O failure: the directory is missing or a file cannot be read |

The report goes to stdout. Diagnostics about the tool itself go to stderr. A missing
`adventure.toml` inside an existing directory is a content error (exit 1), not an I/O failure.

## Output

JSON (default):

```json
{
  "version": 1,
  "adventure": "content/example",
  "valid": false,
  "summary": {"errors": 1, "warnings": 0},
  "errors": [
    {
      "severity": "error",
      "code": "ref-missing-scene",
      "file": "archivist.toml",
      "location": "scenes.reading_room.actions[2].goto",
      "where": "scene reading_room, action 3 (\"Walk to the stacks\"), goto",
      "line": null,
      "column": null,
      "message": "goto 'stackz' does not match any scene in archivist.toml. ..."
    }
  ],
  "warnings": []
}
```

`location` is a stable machine path inside the file: tables by key, lists by zero-based index
(`scenes.reading_room.actions[1].goto`). `where` is the same place in the engine's wording, 1-based
and with the action's label (`scene reading_room, action 2 ("Walk to the stacks"), goto`); the text
format shows it. `line` and `column` are set only for TOML syntax
errors (`toml-syntax`), where the file cannot be read far enough to build a path. Findings are
sorted by file, then errors before warnings, then location.

`--format text` prints the same findings grouped by file, then a one-line verdict. Control and
other non-printable characters from the content are escaped (`\x1b`) so a report cannot drive the
terminal; JSON is escaped by its encoding.

## Codes

Errors make the adventure invalid. Warnings do not.

| Code | Severity | Meaning |
|---|---|---|
| `toml-syntax` | error | The file is not valid TOML (reports line and column) |
| `file-missing` | error | `adventure.toml` is absent |
| `file-encoding` | error | A file is not UTF-8 |
| `file-too-large` | error | `adventure.toml` over 8,192 bytes, a role file over 24,576, or `walkthrough.toml` over 65,536. Only one byte past the limit is read, so a huge file costs no memory |
| `file-symlink` | error | `adventure.toml`, a role file or `walkthrough.toml` is a symbolic link, even a dangling one. The engine opens files inside an adventure without following links, so it could not read it |
| `toml-too-deep` | error | TOML nested too deeply to parse safely |
| `toml-too-many-values` | error | More keys, tables and values than the budget: 512 (`adventure.toml`), 1,536 (role file), 8,192 (`walkthrough.toml`) |
| `save-record-too-large` | error | A role whose largest save record could be over the engine's 4,096 bytes: its longest scene id, every flag its actions set and every item they give, all at once, at the largest sequence number (a bound; flags a save carries from earlier content aren't counted). The size follows the engine's encoder (`engine/tests/data/save-record-sizes.txt` is checked by both test suites) |
| `file-unlisted` | warning | A `*.toml` file that no role uses |
| `format-missing`, `format-unsupported` | error | `format` absent, or an integer other than `1` (`1.0`, `true` and `"1"` give `field-type`) |
| `field-missing` | error | A required field is absent |
| `field-empty` | error | A required text field is blank, or `derived_from` is an empty list |
| `field-type` | error | A field has the wrong type |
| `value-out-of-range` | error | `text_speed < 0`, or `max_length` outside 1 to 32 |
| `unknown-key` | error | An unrecognised key, with a "did you mean" hint (catches `show-if`). The reserved `image` key is exempt |
| `id-invalid` | error | An identifier is not `[a-z][a-z0-9_]*` |
| `id-too-long` | error | The adventure `id` is over 32 characters (the engine's `[a-z][a-z0-9_]{0,31}`) |
| `role-id-too-long` | error | A role `id` is over 32 characters (the same engine rule: it names the role's save files) |
| `length-exceeded` | error | Over the limit, measured after the character conversions: adventure title 38, role name 30, role description 160, scene title 38, action label 36, prompt 120, item name 30 |
| `adventure-id-example` | warning | The id `example` outside a `content/example` directory (saves are keyed by id) |
| `role-duplicate` | error | Two roles share an id |
| `role-file-path` | error | A role `file` breaks the engine's rule: no `/`, `\`, `:`, no leading `.`, printable ASCII, not `adventure.toml` or `walkthrough.toml`; also a name over 255 characters, the storage's limit (the engine has no length rule of its own, so its read fails), or a path the OS refuses as too long |
| `role-file-missing` | error | A role's file does not exist |
| `ref-missing-scene` | error | `start`, `goto`, `clue`, a `derived_from` entry or `end_scene` names a scene that does not exist |
| `ref-missing-item` | error | `take`, `give`, `has:`, an item `clue` or `derived_from` entry, or a walkthrough `items` entry names an undeclared item |
| `ref-missing-role` | error | A `clue`, a `derived_from` entry or a walkthrough section names an unknown role |
| `condition-invalid` | error | A `show_if` entry is not `flag`, `!flag`, `has:item` or `!has:item` |
| `flag-never-set` | error | A condition or walkthrough `flags` entry uses a flag no action sets |
| `flag-never-set` | warning | A `clear` of a flag no action sets (same code, at a `clear` location) |
| `flag-never-used` | warning | A flag is set but no condition or `clear` uses it |
| `item-never-given` | warning | An item is declared but no action gives it |
| `label-duplicate` | warning | Two actions in one scene have the same label |
| `scene-unreachable` | warning | No chain of `goto` links from `start` reaches the scene (conditions ignored) |
| `scene-dead-end` | warning | A scene without actions that is not an ending |
| `role-no-reachable-ending` | error | No ending is reachable from the role's start |
| `ending-has-actions` | error | An ending scene has actions |
| `prompt-answers-missing` | error | A `prompt` without a non-empty `answers` |
| `answers-without-prompt` | error | `answers` without a `prompt` |
| `prompt-field-without-prompt` | warning | `max_length`, `wrong_text`, `clue` or `derived_from` without a `prompt` |
| `answer-empty` | error | An answer that is blank |
| `answer-not-typeable` | error | An answer with anything but printable ASCII; the only whitespace allowed is U+0020 (the message names the code point) |
| `action-no-feedback` | warning | An action with neither `text` nor `goto` (for a prompt: its success branch) |
| `answer-exceeds-max-length` | error | An answer longer (spaces removed) than `max_length` (default 24), or over the 32-character input line with its spaces |
| `clue-format` | error | `clue`, or a `derived_from` entry, is neither `"role_id:scene_id"` nor `"role_id:item:item_id"` |
| `clue-conflict` | error | A prompt has both `clue` and `derived_from` |
| `clue-answer-not-found` | error | The clue's scene (text, details, action texts) or item (name, description) never shows any accepted answer. `derived_from` is never searched for the answer |
| `clue-same-role` | warning | A clue points into the asking role itself, or every `derived_from` entry does (not when an entry is malformed: it has its own error) |
| `clue-duplicate` | warning | A `derived_from` entry repeats an earlier one |
| `char-not-displayable` | warning | A displayed string has a character outside printable ASCII after the spec's conversions; names the character and where |
| `image-not-supported` | warning | `image` is reserved and not displayed yet |
| `walkthrough-role-missing` | warning | A role has no walkthrough section |
| `walkthrough-no-steps` | warning | A walkthrough `steps` list is empty |
| `walkthrough-label-missing` | error | A `choose` or `hidden` label matches no action in the role (labels are compared after the character conversions) |
| `walkthrough-answer-missing` | error | A step chooses a prompt action without an `answer` |
| `walkthrough-answer-unexpected` | error | A step gives an `answer` to an action that has no prompt |
| `walkthrough-step-form` | error | A step is not `{choose}`, `{choose, answer}`, `{choose, answer, wrong = true}` or `{hidden}` |
| `walkthrough-answer-not-typeable` | error | A step's answer is not printable ASCII |
| `walkthrough-answer-too-long` | error | A step's answer cannot be typed within `max_length` (spaces do not count) or the 32-character line |
| `walkthrough-end-not-ending` | error | `end_scene` is not an ending |

## Counting and the TOML version

- **Count budgets.** The count is made on the parsed document: every key counts 1, every table
  counts 1 (the document root, sub-tables and each `[[array-of-tables]]` entry), and every scalar
  value counts 1, array elements included. An array itself is not counted. So `a = 1` is 2, and
  `x = [1, 2]` is 3. This is never higher than the engine's count, so the validator never refuses
  what the engine accepts; on the edge the engine may still refuse a file the validator passes.
  `content/example` uses under a fifth of each budget.
- **TOML 1.0 only.** The spec says TOML 1.0. Python 3.15's `tomllib` also accepts TOML 1.1 (for
  example newlines inside inline tables, `\e` and `\xHH` escapes), which the validator would
  then wrongly accept. `pyproject.toml` therefore requires Python below 3.15 (`.python-version`
  is 3.12, whose `tomllib` is 1.0 only), and a test fails if `tomllib` starts accepting 1.1
  syntax.

## Decisions where the spec is silent

- **Symbolic links.** The engine's host storage (simulator and headless runner) opens every path
  component inside the content root without following links, and the SD card's FAT file system
  has no links at all. So a linked `adventure.toml`, role file or `walkthrough.toml` can't be
  played, and the validator reports `file-symlink` for it. Files are opened the same
  way, so a link swapped in after the check is an I/O failure (exit 5). The adventure directory
  given on the command line is taken as given: a link to an adventure is a convenience, and the
  engine is pointed at the real content directory separately.
- **Flags read but never set are errors.** A condition on such a flag can never be true (or its
  negation is always true), which is almost always a typo. Flags set but never read are warnings.
  Flags are scoped to one role; the walkthrough's `flags` list does not count as "reading" a flag.
- **Clue answers.** With several accepted answers, one appearing in the clue scene is enough.
  "Letters and digits" means ASCII `A-Z`, `a-z`, `0-9`. The clue scene's visible text is its
  `text`, every `details` text and every action's `text`, regardless of conditions.
- **Answer length** is measured after removing whitespace (the engine removes it too), so
  `" 4 2 "` counts as 2. Answers are not typographically converted, so a non-ASCII answer can
  never be typed and is an error.
- **Length limits** apply to displayed text: the spec's conversions are applied first (an em dash
  counts as two characters) and runs of whitespace count as one space.
- **Displayable characters:** printable ASCII, plus line breaks and tabs (layout). Each distinct
  bad character is reported once per field, with the line it first appears on.
- **Reachability** follows `goto` links in all actions and ignores conditions, so it
  over-approximates what a player can reach. An unreachable scene is certainly unreachable;
  a reachable one might still be blocked by flags.
- **Walkthrough checks are static.** The validator cannot know which actions are visible at each
  step, so it checks only that each `choose` label exists somewhere in the role, that `answer`
  appears exactly on prompt actions, and that `end_scene`, `flags` and `items` refer to things that
  exist. If a label is shared by a prompt and a non-prompt action, the answer check is skipped.
  `steps` and `end_scene` are required for each walkthrough role.
- **`hidden` labels must exist.** A `hidden` step passes in the engine when no visible action has
  the label, so a typo would pass for the wrong reason; the validator requires the label to exist
  somewhere in the role.
- **A scene called `item`:** `"role:item"` has two parts, so it is a scene clue for a scene named
  `item`; only the three-part form is an item clue. The same holds for `derived_from` entries.
- **Derived answers prove less.** For `derived_from`, the validator checks only that each entry is
  well formed and that its role, scene or item exists. It never looks for the answer there, and it
  cannot check that the answer can be worked out from those places; its messages say so. Only a
  playtest shows that the deduction is fair, and only the walkthrough shows that the engine accepts
  the answer. A prompt with both `clue` and `derived_from` is an error whatever the values hold,
  as in the engine. The same-role warning fires only when every entry points into the asking
  role, because combining one's own information with the other player's is the point, and not
  when an entry is malformed, since that entry may have been meant for the other role. A repeated
  entry is a warning (`clue-duplicate`), not an error: it is harmless, and the engine accepts it.
- **Example id:** the warning is skipped only when the directory is named `example` inside a
  directory named `content`.
- **Extras beyond the spec's list:** `scene-dead-end`, `file-unlisted`, `clue-same-role`,
  `walkthrough-*` checks, and `show_if` on a scene is reported as an unknown key.

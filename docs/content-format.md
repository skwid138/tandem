# Content format, version 1

An **adventure** is a directory of [TOML](https://toml.io/en/v1.0.0) files. You can write and revise one without touching C++: the engine reads the files on the desktop and from the SD card, and `tools/validate` checks them. [`content/example/`](../content/example/) is a complete working adventure. Use it as the reference. [`content/lighthouse/`](../content/lighthouse/) is a smaller one whose answers the players work out together (see [Derived answers](#derived-answers)).

Version 1 is deliberately small: text, choices, typed answers, flags and an inventory. Images are reserved (see [Not yet supported](#not-yet-supported)).

## Files

```text
<adventure>/
  adventure.toml     # title, settings and the roles
  <role>.toml        # one file per role: its scenes and items
  walkthrough.toml   # optional: the expected solution, run as an automated test
  <role>.tpk         # compiled-content build only: made from <role>.toml by the compiler, never by hand
```

## Concepts

- Each **role** is one player's separate world: its own scenes, items and flags. Roles never share state. A **clue** one player reads is what the other player needs, and the players pass it on by talking.
- A **scene** is a place or moment: a title, some text, and a list of **actions**.
- An **action** is something the player can choose: look closer, go elsewhere, pick something up, or try an answer at a **prompt**.
- **Flags** are named true/false facts about one player's progress (`read_botany`, `cabinet_open`). A flag exists once it is set. It needs no declaration.
- **Items** are things the player carries. They are declared with a name and a description, and the player can look at them in the inventory.
- An **ending** is a scene that finishes that role's story.

## `adventure.toml`

```toml
format = 1                 # required: this document's version
id = "example"             # required: identifier of at most 32 characters, used for the save directory
title = "The Two Keys"     # required, at most 38 characters: shown on the title screen
text_speed = 60            # optional: typewriter reveal in characters per second; 0 = instant (default 60)

[[roles]]                  # one or more; the example has two
id = "archivist"           # required: identifier of at most 32 characters, used for the save files
name = "The Archivist"     # required, at most 30 characters: shown on the role selection screen
description = "..."        # required, at most 160 characters: shown on the role selection screen
start = "reading_room"     # required: the scene this role starts in
file = "archivist.toml"    # required: this role's file, in the same directory
```

## Role files

### Items

```toml
[items.brass_key]
name = "Brass key"                               # required, at most 30 characters
description = "Small and cold, stamped with a leaf."  # required
```

### Scenes

```toml
[scenes.reading_room]
title = "Reading Room"     # required, at most 38 characters
text = """
Lamplight pools on a long oak table.

Against the wall stands a cabinet with four brass dials.
"""                        # required
ending = false             # optional: true makes this scene an ending (default false)

[[scenes.reading_room.details]]     # optional, any number: extra paragraphs
show_if = ["cabinet_open"]          # shown only while these conditions hold
text = "The cabinet stands open."
```

The engine shows a scene's `text`, then each `details` paragraph whose conditions hold, in file order.

An ending scene has no actions. Reaching it finishes that role's story. Scenes themselves have no `show_if`. To make something conditional, use `details` and actions.

**Unknown keys are errors** in both the validator and the engine. A key the format doesn't define is almost always a typo, and a typo such as `show-if` for `show_if` would silently remove a lock. The only exception is the reserved `image` key (see [Not yet supported](#not-yet-supported)).

### Actions

Actions are listed in file order. An action whose `show_if` conditions don't hold is hidden.

```toml
[[scenes.reading_room.actions]]
label = "Walk to the stacks"    # required, at most 36 characters: the menu entry
show_if = ["!cabinet_open"]     # optional conditions
text = "..."                    # optional: shown after the action succeeds
clear = ["flag_a"]              # optional: flags to unset
set = ["flag_b"]                # optional: flags to set
take = ["item_a"]               # optional: items to remove from the inventory
give = ["item_b"]               # optional: items to add to the inventory
goto = "stacks"                 # optional: scene to move to, in the same role
```

When the player chooses an action, its effects apply in this order: `clear`, `set`, `take`, `give`. Then `text` is shown, and finally the player moves to `goto`. Without a `goto`, the player returns to the scene, which shows any details that changed. An action with no effects and only `text` is a way to "look at" something.

Give every action some visible feedback, a `text` or a `goto`. Otherwise choosing it seems to do nothing; the validator warns about this.

### Prompts: typed answers

An action with a `prompt` asks the player to type something. Its effects apply only if the answer is right.

```toml
[[scenes.reading_room.actions]]
label = "Try the cabinet dials"
show_if = ["!cabinet_open"]
prompt = "Four dials. Enter four digits."   # shown above the input line, at most 120 characters
answers = ["4127"]                          # required with a prompt: one or more accepted answers
max_length = 4                              # optional: most non-space characters the player can type (default 24, at most 32)
wrong_text = "The dials click, but the door holds."  # optional (default "Nothing happens.")
clue = "gardener:greenhouse"                # optional: where the other player finds the answer
text = "The door swings open."
set = ["cabinet_open"]
give = ["brass_key"]
```

**Matching answers.** The engine uppercases the typed text and the accepted answers, and removes all whitespace from both, before comparing them. So `fern`, `FERN` and ` f e r n ` all match `"FERN"`. Punctuation counts. Answers must be printable ASCII, because the player types them on the keyboard. The only whitespace allowed is the ordinary space, and a non-breaking space is an error. The typographic conversions under [Text](#text) don't apply to answers.

**`max_length`** limits the characters other than spaces. The input line always accepts spaces, up to 32 characters in total. So `answers = ["NEW YORK"]` works with `max_length = 7`. An answer longer than its `max_length`, or longer than 32 characters including spaces, can never be typed, and the validator reports it as an error.

**Wrong answers** show `wrong_text` and change nothing. Players can try again as often as they like.

**`clue`** documents the co-op link: where in another role the answer is written, to be read out. Pointing at the same role is reported as a warning. It takes one of two forms:

- `"<role>:<scene>"`: the answer is in that scene, in its `text`, its `details` or its actions' `text`.
- `"<role>:item:<item>"`: the answer is in that item's `name` or `description`, for example a note the other player carries.

The validator checks that the answer actually appears there; with several accepted answers, one appearing is enough. It removes everything except letters and digits from those texts and from the answer, ignores case, and looks for the answer as a substring. So a greenhouse that says "4, 1, 2, 7" satisfies the answer `4127`. If the players have to work the answer out rather than read it, use `derived_from` instead.

### Derived answers

The engine only compares what the player types with `answers`. The players do the reasoning, so a puzzle whose answer is worked out rather than read already plays: arithmetic, a cipher, unscrambling, a deduction, or combining what both players see. Only the `clue` check expects the answer to be written somewhere. For such a prompt, name the places the players combine with `derived_from` instead:

```toml
[[scenes.stairs.actions]]
label = "Try the number wheels"
prompt = "Four number wheels. Enter four digits."
answers = ["2866"]                              # the 125 steps here plus 2741, the buoy's number
max_length = 4
derived_from = ["keeper:stairs", "pilot:buoy"]  # optional: where the pieces are found
```

- **Form.** A list of one or more places, each written like a `clue`: `"<role>:<scene>"` or `"<role>:item:<item>"`. A place may be in either role, including the asking player's own (here, the steps the Keeper counts). The order doesn't matter.
- **Either `clue` or `derived_from`.** A prompt can't have both; that is an error.
- **What is checked.** Each place must be well formed and name a role of the adventure (the validator and the engine) and a scene or item that exists (the validator, which reads every role file). Nothing looks for the answer there. Nothing can check that the answer can really be worked out from those places, or that the reasoning is fair: the walkthrough proves only that the engine accepts the answer, and only a playtest shows that players find it.
- **Warning.** If every place is in the asking player's own role, the validator warns: the answer then needs nothing from the other player.
- **No effect on play.** Like `clue`, `derived_from` is documentation that the validator checks. Without a `prompt` it is ignored, and the validator warns.

There is no arithmetic, cipher or expression in the format itself. Work the answer out while writing, and put the result in `answers`. [`content/lighthouse/`](../content/lighthouse/) has one arithmetic answer and one shift cipher, each combining both roles.

## Conditions

`show_if` is a list of conditions, and all of them must hold:

| Condition | Holds when |
|---|---|
| `"flag_name"` | the flag is set |
| `"!flag_name"` | the flag is not set |
| `"has:item_id"` | the item is in the inventory |
| `"!has:item_id"` | the item is not in the inventory |

There is nothing else: no "or", no numbers, no expressions. If a scene needs "or", give it two actions.

## Identifiers

Scene, item, role and flag identifiers match `[a-z][a-z0-9_]*`. They are case-sensitive. Role ids, like the adventure's `id`, have at most 32 characters (`[a-z][a-z0-9_]{0,31}`), because they name save files. Scenes and items are scoped to their role file, so both roles may have a scene called `start`.

## Text

These rules apply to every displayed string (`title`, `text`, `label`, `prompt`, item names and descriptions, and so on):

- **Paragraphs:** a blank line starts a new paragraph. Single line breaks and runs of spaces become one space, so you can wrap lines in the file however you like. The engine wraps text to the screen.
- **Characters:** the screen font has printable ASCII only. The engine converts common typographic characters, so text pasted from a chat or a word processor still looks right:

  | In the file | Shown as |
  |---|---|
  | `‘` `’` | `'` |
  | `“` `”` | `"` |
  | `–` (en dash) | `-` |
  | `—` (em dash) | `--` |
  | `…` | `...` |
  | non-breaking space | space |

  Any other non-ASCII character is shown as `?`, and the validator reports it.
- **Lengths:** the screen shows 39 characters per line and 11 lines of text below the title bar. The length limits keep titles and menu entries on one line, and keep a prompt's input line on screen. They are measured after the character conversions, and going over a limit is an error. The adventure's `title` has the same 38-character limit as a scene's.

### Size limits

The device has little memory: parsing a file needs several times its size in RAM. So the engine and the validator refuse files over these limits:

| File | At most |
|---|---|
| `adventure.toml` | 8 KB (8,192 bytes) |
| each role file | 24 KB (24,576 bytes), about 4,000 words |
| `walkthrough.toml` | 64 KB (desktop only) |

**Nesting and counts.** The engine also refuses a file that nests deeper than the format ever needs. That is 6 levels as the parser counts them, where table headers and each dotted-key part are levels, so `[[scenes.x.actions]]` with `show_if` is already 6. It also refuses a file with more keys, tables and values in total than:

| File | Keys, tables and values |
|---|---|
| `adventure.toml` | 512 |
| each role file | 1,536 |
| `walkthrough.toml` | 8,192 |

Real content uses about 30 per KB, so a 24 KB role file stays well under its budget. These limits protect the device's small stack and memory from hostile files, which would otherwise need 24–35 times their size in RAM. They may be raised once they are measured on the device [HW].

**TOML version.** Write TOML 1.0. The engine's parser also accepts TOML 1.1 syntax, but the validator reads 1.0 only, so 1.1-only syntax (for example, newlines inside inline tables) fails validation.

**Adventure ids:** an adventure `id` is an identifier of at most 32 characters (`[a-z][a-z0-9_]{0,31}`), because it names the adventure's save directory. Saves are kept per adventure `id`. So two adventures with the same `id` share saves and overwrite each other's progress. Give every adventure its own `id`; the validator warns about the example's `id` used anywhere else.

**Save record size.** A role's progress is saved as one record of at most 4,096 bytes ([ADR-0004](adr/0004-save-slots.md)): the scene, every flag that is set and every item held, each by its id, plus the adventure and role ids. The validator refuses a role whose largest record could be over that: it counts the longest scene id, every flag some action sets and every item some action gives, all at once, at the largest sequence number a save can carry. That is a bound, not a search: play may never hold all of them together, and flags that are only read or cleared, or items never given, don't count. With ids of about ten characters a role can set a few hundred flags. A save from an earlier version of the content may also hold flags this content no longer mentions; the engine keeps them, the validator can't count them, and they take room in the same record. If a record doesn't fit in play, saving fails and the game says so; the previous save stays as it was.

### TOML pitfalls

- **Quotes inside text:** in a `"..."` string, write `\"` for a quote, or use single quotes on the outside (`'She said "no".'`), or a `"""` multi-line string. An unescaped quote is the most common syntax error.
- **Backslashes:** in `"..."` and `"""..."""` strings a backslash starts an escape, so `\q` is an error. Write `\\`, or use `'...'` / `'''...'''` literal strings.
- **Tables in order:** each `[[scenes.<id>.actions]]` belongs to the scene named in its header. The header has to name the scene; its position in the file doesn't decide that.
- **One value per key:** a key can't appear twice in the same table. A second `text =` in one action is a syntax error.

## `walkthrough.toml`: the automated solution

A walkthrough plays each role through its solution with the real engine and checks where it ends. It is a regression test for the content: if an edit breaks the solution, the test fails.

```toml
[roles.gardener]
steps = [
  { hidden = "Enter the greenhouse" },                         # the lock holds before the puzzle
  { choose = "Take the watering can" },
  { choose = "Turn the letter wheels", answer = "rose", wrong = true },  # must be rejected and change nothing
  { choose = "Turn the letter wheels", answer = "fern" },      # must be accepted
  { choose = "Enter the greenhouse" },
  { choose = "Water the trays", answer = "1 2 3", wrong = true },
  { choose = "Water the trays", answer = "3 1 4" },
]
end_scene = "bloom"             # required: the ending the role must reach
flags = ["greenhouse_open"]     # optional: flags that must be set at the end
items = ["watering_can"]        # optional: items that must be carried at the end
```

The steps run in order, in the scene the player is in at that point:

| Step | Checks |
|---|---|
| `{ choose = "<label>" }` | An action with this label is visible, and the step chooses it. |
| `{ choose = "<label>", answer = "<text>" }` | The action is a prompt, and the step types the answer, which the engine must accept. |
| `{ choose = "<label>", answer = "<text>", wrong = true }` | The engine must reject the answer, and nothing may change. |
| `{ hidden = "<label>" }` | No visible action has this label, although some action in the role does (so a typo cannot make the check pass). Use it to prove that a lock holds until its puzzle is solved. |

- `steps` and `end_scene` are required for each role in the walkthrough, and `end_scene` must be an ending. A role without a section is reported as skipped, not as a failure.
- Labels are compared as displayed, after the character conversions, so a curly apostrophe matches a straight one.
- An answer has to be typeable: printable ASCII, within the action's `max_length` and 32 characters in total, even with `wrong = true`.
- `flags` and `items` must name flags that the content sets and items it declares.
- [`content/example/walkthrough.toml`](../content/example/walkthrough.toml) is the complete, working example.

## Compiled role packages

**Status:** an opt-in candidate. Implemented and automatically validated on the desktop; not hardware-validated [HW]. The default firmware and the simulator read TOML as described above, and TOML stays the authoring format.

The compiled-content firmware build (`env:cardputer-d2`, see [firmware/cardputer/README.md](../firmware/cardputer/README.md)) never parses a role's TOML on the device. Each role is read instead from its **package**, `<stem>.tpk`, which the host compiler makes from `<stem>.toml`. `adventure.toml` stays TOML on the card. A package is a build product: compile it again after every edit, and never edit it.

```sh
# Stage an adventure for the card: <out>/<dir>/adventure.toml and one .tpk per role.
# out/ and every *.tpk are git-ignored: a package holds the role's whole text.
build/platform/headless/tandem-headless compile --content content --adventure example --out out/staged
# Copy out/staged/example to /tandem/adventures/example on the card.
```

The compiler uses the engine's own loader, so it applies the TOML path's rules to the content, with the same messages, under the larger file limits below. It refuses a role, and writes nothing for the adventure, when:

- the package would be over **32,768 bytes**, the most the device reads for one role [HW: provisional, to be confirmed by measurement: the device holds the whole package in one block of memory while the role is loaded];
- the role's largest save record could be over 4,096 bytes (the same bound as the validator, [Save record size](#size-limits); the device's reader applies it too);
- one scene's text (title, text, details, labels, results, prompts and answers, each counted every time the scene uses it), or all the items' names and descriptions together, would be over 32,768 bytes: the most the device lays out at once;
- two roles would be staged under one package name: the card doesn't tell names apart by case, and `file = "story"` and `file = "story.toml"` both stage as `story.tpk`.

The role TOML it reads may be up to twice the TOML path's limits (48 KB, 3,072 keys, tables and values), because the device never parses it. Such a role plays only in the compiled build. The validator still applies the TOML limits, so it fails validation even though it compiles (a compiled mode for the validator is deferred until a role needs one: owner decision, 2026-12-19), and plain `walkthrough` fails it too; `walkthrough --compiled` checks it (below).

**Saves are the same.** A save names scenes, flags and items by their ids, never by a position in a file, so the TOML build and the compiled build write the same bytes and resume each other's saves, as long as the packages were compiled from the same TOML. The tests check this along every reference walkthrough.

**A package doesn't know its TOML changed.** The device checks only that a package is for this adventure, role and start scene. A package compiled before an edit plays the content as it was, and a save from newer content is resumed under [ADR-0004's rule for content that changed](adr/0004-save-slots.md): items it doesn't know are dropped, and a scene it doesn't know goes back to the start. Its next save keeps only what it knows, so going back to the TOML build afterwards doesn't bring them back. So, for the compiled build: stage only what `compile` writes (`adventure.toml` and the packages, no role TOML), compile again after every edit, and don't switch one card between the builds while its TOML and packages differ. `walkthrough --compiled --packages` tells you whether a staged folder is still what the TOML compiles to (below).

**The same content gives the same bytes.** A package is a pure function of the content: reformatting the TOML (comments, spacing, quoting, table style) doesn't change it, and nothing in it depends on time, paths or the machine. `compile` reports each role's sizes and the SHA-256 of its TOML and its package, for provenance.

**What the device checks.** On loading a role the device checks the package before using any of it: its size against the limit, the header, the index and every scene against their CRC-32s, every offset, count and span against the bounds of the file, the digest that ties every scene to one compile, and the role's largest save record by the compiler's own bound, so a package the compiler wouldn't write is refused on loading, not at its first save. (Progress resumed from an earlier version of the content can still hold more than this content's bound: see [Save record size](#size-limits).) Then it checks that the package was compiled for this adventure, this role and this start scene. A package that fails shows the error screen, names the file, and changes no save; Enter tries again, so a corrected card plays on:

| Message (after `<dir>/<stem>.tpk:`) | Meaning |
|---|---|
| the package is missing | No package beside `adventure.toml` for this role: compile and copy it. |
| the package can't be read | The card couldn't be read. On the desktop with `--compiled`: the TOML beside it doesn't compile, and the compiler's message is in the log. |
| the package is cut short | Copied only in part. |
| not a Tandem package | Some other file has the name. |
| the package needs a newer engine | Compiled by a newer compiler, or for a newer content format. |
| the package was made for an older engine: compile it again | Compiled by an older compiler. |
| the package header is damaged, the package index is damaged, a scene in the package is damaged | Damaged on the card, or not made by the compiler. |
| the package is larger than this engine allows | Over one of this engine's limits: its size, its number of scenes or names, the total length of its ids, a scene's or the items' text, or its largest save record. A package from this compiler is always within them. |
| the package's parts don't match: it changed on the card, or was copied only in part | Parts of two different compiles. |
| the package is for another adventure or role: compile it again | Copied under the wrong name or into the wrong adventure. |

**Checking packages on the desktop.** `tandem-headless walkthrough --compiled` plays each role's walkthrough through the game twice, once from the TOML and once from a package compiled fresh, with the same keys in lockstep. Both must show the same screens and write the same save files after every step, the package must be where the rules are (scene, flags, items) after every step, and saves along the way must resume the same way in both. A role over the TOML path's limits, which only its package plays, is checked against the rules alone (`"packageOnly": true`): no TOML game can open it. With `--packages <out>` it compares the packages staged by `compile` instead, and first checks that the staged `adventure.toml` and every package are byte for byte what the TOML compiles to now (the compiler is deterministic); if not, it fails with "compile again". `tandem-headless play --compiled` and `tandem-sim --compiled` play from packages compiled fresh from the TOML whenever it changes. When the TOML doesn't compile, the game's error screen says the package can't be read, and the compiler's message goes to the log (`compileError` in the headless report, the simulator's log).

**The layout** is described byte by byte in [`platform/host/package_writer.hpp`](../platform/host/package_writer.hpp) and read by [`engine/src/package.hpp`](../engine/src/package.hpp). It is container version 2, and it is not frozen: a later engine may refuse an older package and ask for it to be compiled again.

## Checks

| Check | What it tells you | Where |
|---|---|---|
| **Structural validation** | Files parse; required fields exist; references resolve (scenes, items, `start`, `goto`, `clue`, `derived_from`); identifiers and lengths are valid; characters are displayable; every scene can be reached; each role has an ending; flags in conditions are set somewhere; clue answers appear where `clue` says. Not whether a derived answer can be worked out | `tools/validate` (Python) |
| **Deterministic progression** | The walkthrough reaches each role's ending, with the engine's real rules | the headless runner, in the automated tests |
| **Compiled parity** | A role's package plays its walkthrough exactly as its TOML does: the same screens, the same save bytes, the same resumes (for a role only its package plays: as the rules do). With `--packages`, that a staged folder is current | `tandem-headless walkthrough --compiled`, in the automated tests |
| **Human playtesting** | Whether the puzzles are fair, clear and fun, the clues are findable, derived answers can be worked out, and the pacing works | two people, ideally strangers to the solution |

The first three catch mistakes. Only the fourth tells you whether the game is good.

## Not yet supported

- `image = "images/<name>.bmp"` on a scene is reserved for illustrated scenes. The validator warns that it is not yet displayed.
- Sounds chosen by content. The engine plays its own built-in cues (for example for an accepted or a rejected answer; see [Sound cues](architecture.md#sound-cues)), and an adventure can't add, change or turn off any of them.
- Animation beyond the typewriter reveal, and any communication between devices.

## Versioning

`format` is the version of this document, an integer (`1`, not `1.0`). The engine refuses content with a version it doesn't know and shows an error screen. Changes that keep old content valid don't bump the version.

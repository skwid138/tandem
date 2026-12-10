# Content format, version 1

An **adventure** is a directory of [TOML](https://toml.io/en/v1.0.0) files. You can write and revise one without touching C++: the engine reads the files on the desktop and from the SD card, and `tools/validate` checks them. [`content/example/`](../content/example/) is a complete working adventure. Use it as the reference.

Version 1 is deliberately small: text, choices, typed answers, flags and an inventory. Images are reserved (see [Not yet supported](#not-yet-supported)).

## Files

```text
<adventure>/
  adventure.toml     # title, settings and the roles
  <role>.toml        # one file per role: its scenes and items
  walkthrough.toml   # optional: the expected solution, run as an automated test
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
id = "example"             # required: identifier, used for the save directory
title = "The Two Keys"     # required: shown on the title screen
text_speed = 60            # optional: typewriter reveal in characters per second; 0 = instant (default 60)

[[roles]]                  # one or more; the example has two
id = "archivist"           # required: identifier
name = "The Archivist"     # required: shown on the role selection screen
description = "..."        # required: one or two sentences, shown on the role selection screen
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

Keys the format doesn't define are reported by the validator as warnings (often a typo, such as `show-if`), and the engine ignores them.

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

When the player chooses an action, its effects apply in this order: `clear`, `set`, `take`, `give`. Then `text` is shown, and finally the player moves to `goto`. An action with no effects and only `text` is a way to "look at" something.

### Prompts: typed answers

An action with a `prompt` asks the player to type something. Its effects apply only if the answer is right.

```toml
[[scenes.reading_room.actions]]
label = "Try the cabinet dials"
show_if = ["!cabinet_open"]
prompt = "Four dials. Enter four digits."   # shown above the input line
answers = ["4127"]                          # required with a prompt: one or more accepted answers
max_length = 4                              # optional: input length limit (default 24, at most 32)
wrong_text = "The dials click, but the door holds."  # optional (default "Nothing happens.")
clue = "gardener:greenhouse"                # optional: where the other player finds the answer
text = "The door swings open."
set = ["cabinet_open"]
give = ["brass_key"]
```

**Matching answers.** The engine uppercases the typed text and the accepted answers, and removes all whitespace from both, before comparing them. So `fern`, `FERN` and ` f e r n ` all match `"FERN"`. Punctuation counts. Answers must be printable ASCII, because the player types them on the keyboard. The typographic conversions under [Text](#text) don't apply to answers. `max_length` is compared with the answer after whitespace is removed.

**Wrong answers** show `wrong_text` and change nothing. Players can try again as often as they like.

**`clue`** names a role and scene, `"<role>:<scene>"`, and documents the co-op link: the answer is found in that scene of another role (pointing at the same role is reported as a warning). The validator checks that the answer actually appears there; with several accepted answers, one appearing is enough. It removes everything except letters and digits from that scene's texts (its `text`, its `details` and its actions' `text`) and from the answer, ignores case, and looks for the answer as a substring. So a greenhouse that says "4, 1, 2, 7" satisfies the answer `4127`.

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

Scene, item, role and flag identifiers match `[a-z][a-z0-9_]*`. They are case-sensitive. Scenes and items are scoped to their role file, so both roles may have a scene called `start`.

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
- **Lengths:** the screen shows about 40 characters per line. The length limits above keep titles and menu entries on one line. They are measured after the character conversions.

## `walkthrough.toml`: the automated solution

A walkthrough plays each role through its solution with the real engine and checks where it ends. It is a regression test for the content: if an edit breaks the solution, the test fails.

```toml
[roles.archivist]
steps = [
  { choose = "Walk to the stacks" },
  { choose = "Try the cabinet dials", answer = "1111" },   # a wrong answer: must change nothing
  { choose = "Try the cabinet dials", answer = "4127" },
]
end_scene = "drawer"            # required: the scene the role must end in
flags = ["cabinet_open"]        # optional: flags that must be set at the end
items = ["brass_key"]           # optional: items that must be carried at the end
```

- `steps` and `end_scene` are required for each role in the walkthrough.
- `choose` names a currently visible action by its exact label. The walkthrough fails if no visible action has that label.
- `answer` is required for a prompt action, and not allowed otherwise.

## Checks

| Check | What it tells you | Where |
|---|---|---|
| **Structural validation** | Files parse; required fields exist; references resolve (scenes, items, `start`, `goto`, `clue`); identifiers and lengths are valid; characters are displayable; every scene can be reached; each role has an ending; flags in conditions are set somewhere; clue answers appear where `clue` says | `tools/validate` (Python) |
| **Deterministic progression** | The walkthrough reaches each role's ending, with the engine's real rules | the headless runner, in the automated tests |
| **Human playtesting** | Whether the puzzles are fair, clear and fun, the clues are findable and the pacing works | two people, ideally strangers to the solution |

The first two catch mistakes. Only the third tells you whether the game is good.

## Not yet supported

- `image = "images/<name>.bmp"` on a scene is reserved for illustrated scenes. The validator warns that it is not yet displayed.
- Sound, animation beyond the typewriter reveal, and any communication between devices.

## Versioning

`format` is the version of this document. The engine refuses content with a version it doesn't know and shows an error screen. Changes that keep old content valid don't bump the version.

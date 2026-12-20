# Writing and playtesting an adventure

This is the workflow for writing a real adventure without touching C++: write TOML files, check them, play them in the simulator, and lock the solution in with a walkthrough. The format is defined in [content-format.md](content-format.md), and [`content/example/`](../content/example/) is a complete small adventure to copy from.

Everything here runs on the Mac. Nothing here says anything about the device.

## 1. Set up once

Build the project ([README](../README.md#build-and-test-macos)):

```sh
cmake -S . -B build
cmake --build build -j
```

Keep personal adventures in `private/`, which Git ignores ([private/README.md](../private/README.md)):

```sh
mkdir -p private/adventures
cp -R content/example private/adventures/mygame
```

Then change `id` and `title` in `private/adventures/mygame/adventure.toml`.

## 2. Write

- Each role gets its own file of scenes, items and actions. Each role's world is separate. The co-op comes from clues, of two kinds:
  - **Literal clue:** the answer to one role's prompt is written in the other role's text, to be read out. Record it with `clue = "<role>:<scene>"` (or `"<role>:item:<item>"`). The validator then checks that the answer really appears there.
  - **Derived answer:** the players work the answer out from what they see: add two numbers, decode a shifted word, unscramble letters, combine one player's key with the other's message. Record the places with `derived_from = ["<role>:<scene>", ...]`, in both roles when both contribute. The validator checks only that those places exist. It can't check that the answer can be worked out from them, and neither can the walkthrough, which proves only that the engine accepts the answer. Only a playtest shows that players can work it out. See [Derived answers](content-format.md#derived-answers) and [`content/lighthouse/`](../content/lighthouse/).
- **Writing a derived puzzle:**
  - State the rule where a player sees it ("ADD THE STEPS BELOW TO THE NUMBER OF THE BELL BUOY", "each letter is moved three places along"). Players can't guess an operation nobody mentions.
  - Make every piece unambiguous out loud: digits or number words, and which way a shift goes.
  - Accept the forms players will reasonably type. Spaces and case never matter, but punctuation does, so list variants: `answers = ["32", "THIRTY TWO", "THIRTY-TWO"]`, with a `max_length` that fits the longest (here 10).
  - Make the answer too big to find by trying everything. Two digits are at most 100 tries, which one player can do alone; four digits (10,000) or a word are not. A shift cipher can be cracked alone by trying every shift, which is fine when asking the other player is quicker.
  - Let `wrong_text` point to the other player. In the walkthrough, add a `wrong = true` step for a likely slip, such as one player's number without the other's. It proves only that this one guess is rejected, not that one player can't find the answer alone: that depends on the size of the answer, and a playtest shows it.
- **Writing with an AI assistant:** give it [content-format.md](content-format.md) and the example's four files, and ask it to write in exactly that format. Then validate what comes back. Expect a few broken references, and fix them from the validator's messages.
- Typographic quotes, dashes and `…` are fine; the engine converts them. Other non-ASCII characters (accents, emoji) can't be displayed, and the validator flags them.

## 3. Check the structure

```sh
uv run --project tools/validate tandem-validate --format text private/adventures/mygame
```

This catches broken references, typos in key names, unreachable scenes, missing endings, text too long for the screen, undisplayable characters, and clues whose answer isn't where the `clue` says. For `derived_from` it checks only that the places exist, never the deduction. **Exit 0 means valid** (warnings are allowed). It doesn't tell you whether the game can actually be finished, whether a derived answer can be worked out, or whether it's fun.

## 4. Play it

Both players side by side, one Mac:

```sh
build/platform/desktop/tandem-sim --content private/adventures --adventure mygame --saves private/saves
```

- F1 and F2 switch the active player.
- **F5 reloads the files after an edit and keeps your progress.**
- If a file is broken, the view shows an error screen naming the file, the line and the problem. Fix it, then press Enter in that view (or F5) to try again. Each press is one attempt; the progress and the saves are kept as they were.
- F6 starts the active player over.
- F12 saves screenshots to `out/`.
- Ctrl+Q quits.
- On a Mac keyboard, hold fn for the F-keys.

**A real playtest:** two people, each seeing only their own screen, talking as they would on the day. Run one window per person, on separate Macs if possible:

```sh
build/platform/desktop/tandem-sim --role archivist --content private/adventures --adventure mygame --saves private/saves/a
build/platform/desktop/tandem-sim --role gardener --content private/adventures --adventure mygame --saves private/saves/b
```

Game keys, provisional until the Cardputer keyboard is verified (`engine/src/keys.cpp`):

| Key | Does |
|---|---|
| any key while text is appearing | show all of it at once |
| Enter | open the actions; confirm |
| 1–9 | pick that action (or role) |
| Up/Down, or `;` and `.` | move or scroll |
| `i` | inventory |
| Esc or Backspace | back |
| Enter on the error screen | try again (reads the files again) |
| at a prompt: type, Backspace, Enter | type an answer, erase, try it |
| at a prompt: Enter with nothing typed, or Esc | go back to the actions (nothing is tried) |

The screen shows 39 characters per line, with 11 lines of text below the title bar.

**On the Cardputer** (designed, not yet validated on the device [HW]): an error screen names the file and the problem. Switch nothing off: take the SD card out, fix the file on a computer, put the card back and press Enter. The game remounts the card and loads again. With the compiled-content build (`cardputer-d2`), the card holds packages, not role TOML: fix the TOML, compile again, copy the staged files over the old ones, then put the card back and press Enter (see [content-format.md, Compiled role packages](content-format.md#compiled-role-packages)). Saved progress is never changed by a failed load or a retry; if a save file itself can't be read, the game waits on the error screen instead of starting the role over or going back to an older save. So it does for a save file from a newer version of the game (or one larger than this version reads): the error says a newer version may be needed, and from that error only Restart this role, after a confirmation that says so, replaces it. If a save file stays unreadable, Escape on that screen opens a menu. When the other save file can be read, Use the save that can still be read plays on from it (which may go back to an earlier point), after a confirmation that names the unreadable file, which the next save replaces. Restart this role, after its confirmation, starts the role over and writes fresh saves, writing the save that can still be read last. If a file other than that one can't be written (or read back), the role doesn't start over, and the screen names the file and says what the saves hold now; if only the last one fails, the fresh start already outranks it, so the role has started over. Restart is also the way out when saving keeps failing because the save files changed (another card, a restored backup): it writes over them. A card pulled mid-game makes saving fail ("Saving failed! Progress may be lost."); put it back, and the next action saves again. Put in a different card (or replace a save folder with a backup) and the game notices before its next save and doesn't save over what it holds: saving keeps failing, leaving the role says the save files have changed, and choosing the role again loads what is there. Choosing another role or adventure while a save is failing asks first: put the card back and the progress is saved on the way out, or choose "leave anyway" to drop what wasn't saved.

## Several adventures

Each adventure is its own directory under the content folder, and each keeps its own saves:

```sh
build/platform/desktop/tandem-sim --library --content private/adventures --saves private/saves
```

- `--library` starts every view on a list of the adventures in `--content`, by directory name. Choose one with its number (or `;` `.` and Enter), then a role. Escape on the role selection goes back to the list, and the in-game menu (Escape on a scene) has **Choose another adventure**. Progress is kept: each adventure and each role resumes where it was.
- Saves are kept under the adventure's `id`, not its directory. **Give every adventure its own `id`**, of at most 32 characters (role ids too). If two directories share one, the library shows both as unplayable ("same id as …") until one is changed, so their saves never mix. Progress belongs to one adventure `id` and one role `id`, and never moves to another. Changing an `id` gives the adventure the saves under the new id (none, at first, so it starts from the beginning); the old id's saves stay on the card, unused, and come back if the id is changed back. That holds while the adventure is being played, too: when its files are read again (F5 in the simulator, or Enter on an error screen), the role goes on from the new id's saves as if it had just been chosen. If some of the progress couldn't be saved, it is dropped, and the game says so, and whether the role goes on from a save under the new id or starts from the beginning. Changing a role's `id` keeps its progress under the old role id, as changing an adventure's does. When the role was chosen on the title screen, the role is gone, so the player chooses a role again, and anything that couldn't be saved is dropped with a message. When the platform fixes the role, the error names the missing role, and the progress in memory is kept on the error screen until the role's id is back. Editing anything else under the same ids keeps the progress (see "content that changed since the save" in ADR-0004).
- A directory whose `adventure.toml` doesn't load is listed as "(can't be loaded)". Choosing it shows the error; fix the file and press Enter.
- Hidden directories (names starting with `.`) are ignored. More than 16 directories in the content folder is an error.

**On the SD card** the firmware opens on the same library, listing `/tandem/adventures` (implemented, not yet validated on the device [HW]):

```text
/tandem/adventures/<dir>/adventure.toml, <role>.toml, ...   one directory per adventure
                     (the cardputer-d2 build: adventure.toml, <role>.tpk, ... as `compile` stages them)
/tandem/saves/<id>/slot0/<role>.sav, slot1/<role>.sav       written by the game, per adventure id
```

## 5. Lock in the solution

Write `walkthrough.toml` with each role's steps (see the spec), then:

```sh
build/platform/headless/tandem-headless walkthrough --content private/adventures --adventure mygame
```

It plays every role through the real engine and checks that each reaches its ending. Run it after every edit: if a change breaks the solution, it fails and says at which step.

Screenshots of any moment, without a window:

```sh
build/platform/headless/tandem-headless play --content private/adventures --adventure mygame --role archivist --keys "wait:5000 enter" --screenshot out/archivist-actions.png
```

## Three kinds of checking

| | Answers | Tool |
|---|---|---|
| Structural validation | Are the files well formed and consistent? | `tandem-validate` |
| Deterministic progression | Can each role be finished, exactly as written? | `tandem-headless walkthrough` |
| Human playtesting | Is it fair, clear and fun? Are the clues findable? Does it take about ten minutes? | people |

Only the last one tells you whether the game is good. Playtest early with people who don't know the answers.

## Playtest checklist

- [ ] Each player needs something only the other can see, at least once in each direction.
- [ ] Every clue can be read out loud unambiguously: numbers, spelling, left and right.
- [ ] Every derived answer can be worked out from what the players see, with no missing piece, and its rule is stated somewhere ("add", "three places back").
- [ ] Neither player is stuck waiting for long. Alternate who needs help.
- [ ] Wrong answers give a gentle hint, not just "Nothing happens".
- [ ] Multiple-choice puzzles and short codes can't be solved by trying every option, unless that's fine.
- [ ] The endings land at about the same time for both players.
- [ ] Nothing personal is in `content/`: personal adventures stay in `private/`.

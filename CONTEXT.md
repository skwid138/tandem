# Glossary

One-sentence definitions of the project's terms. The content format's details live in [docs/content-format.md](docs/content-format.md).

## Language

**Adventure**:
A directory of TOML content files that the engine plays: its title, roles, scenes, items and an optional walkthrough.

**Library**:
Every adventure directory in the content storage, offered on one screen, each keeping its own saves under its id.

**Role**:
One player's perspective and separate world inside an adventure, with its own scenes, items and state.
_Avoid_: character (a role may involve several), player (the person, not the role)

**Player**:
The person holding one device and playing one role.

**Scene**:
A place or moment in a role's world: a title, text, conditional details and actions.
_Avoid_: room, screen (a screen is a UI view)

**Action**:
A menu choice in a scene that may reveal text, change flags or items, or move the player to another scene.

**Prompt**:
An action that asks the player to type an answer and takes effect only when the answer matches.

**Clue**:
Information shown to one role that the other role needs, passed on by the players talking.

**Derived answer**:
A prompt's answer that the players work out together from clues, by combining, calculating or decoding, rather than read anywhere; its sources are named with `derived_from`, and validation checks only that they exist.

**Flag**:
A named true/false fact about one role's progress.

**Item**:
A declared object a role can carry in its inventory.

**Ending**:
A scene that finishes a role's story.

**Walkthrough**:
A content file listing each role's solution steps, played by the real engine as an automated test.

**Save slot**:
One of the two alternating files holding a role's saved progress, each with a sequence number and a checksum, kept under one adventure id and one role id; progress never moves between ids.

**Engine**:
The portable C++ library that loads content, applies the rules, keeps state and draws screens.

**Platform backend**:
Code that connects the engine to one environment by presenting frames, delivering keys and providing storage: the simulator, the headless runner or the firmware.

**Retry**:
One attempt, from one key press on the error screen, to load the content again after refreshing the storage, without restarting and without touching any save.

**Storage refresh**:
A platform backend re-establishing access to its storage, such as remounting a re-inserted SD card, just before the engine reads it again at the player's request or saves again after a failed save.

**Cue**:
A neutral sound event the engine reports, such as select or rejected, that always goes with something visible on screen; a platform may play it or ignore it.

**Simulator**:
The desktop program that runs two independent games side by side, one per role.

**Headless runner**:
The command-line program that plays walkthroughs and key scripts without a window and writes screenshots.

**Key script**:
A recorded sequence of key events that drives a game in tests.

## Relationships

- An adventure has one or more roles. Each role has scenes and items. A scene has actions.
- A game is one adventure and one role on one device. Two games never share state.
- A walkthrough proves that a role can be finished. Only human playtesting shows whether it is fun.

## Flagged ambiguities

- **"Character"** may mean a role or a person in the story. Use role for the player's perspective.
- **"Screen"** means the UI view (title, scene, prompt), never a scene.
- **"Cue" and "clue"** look alike but are unrelated: a cue is a sound event from the engine; a clue is information one role passes to the other.

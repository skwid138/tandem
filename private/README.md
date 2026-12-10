# private/

Everything here except this README is ignored by Git. Personal material goes here:

- the real adventure, written for specific players (names, personal references, dialogue)
- personal photographs and artwork made from them
- anything else that identifies a player

Suggested layout:

```text
private/
  adventures/<name>/   # a real adventure, in the same format as content/example
  art/                 # source artwork and personal images
```

Point the simulator or the headless runner at `private/adventures/<name>` to play a private adventure. Git ignoring a directory is not a backup: keep a copy elsewhere.

# CLAUDE.md: agent instructions for tandem-adventure

A portable cooperative adventure engine and game for the M5Stack Cardputer ADV, with a desktop simulator. Start with [README.md](README.md), [CONTEXT.md](CONTEXT.md) (use its terms), [docs/architecture.md](docs/architecture.md) and [docs/content-format.md](docs/content-format.md).

## Roles

The owner decides product and creative direction. The owner and an AI assistant write the real story, puzzles and art separately. The agent owns engineering execution of approved work. Propose new features or material scope changes before building them.

## Hard boundaries (owner approval required every time)

- Flashing, erasing or writing to any physical device.
- Any RF transmission. This game uses no radio.
- Creating or publishing a remote repository, pushing, and any upstream post.
- Force pushes, history rewrites, and anything else hard to reverse.

## Privacy

- Never track personal material: real names, photographs, personalized story, dialogue or art, or anything identifying the players. It goes in `private/` (git-ignored) or outside the repository. Tracked content is neutral placeholder content.
- Before every commit, inspect the staged diff.

## Evidence

- Label material technical claims: **[V]** verified against a cited primary source, **[S]** secondary source, **[I]** inference, **[HW]** needs physical validation, **[?]** unresolved. Cite URLs with versions or commit SHAs and a date.
- Keep three states apart: **implemented**, **automatically validated**, **hardware-validated**. A simulator or a desktop test is never evidence about the device.

## Engineering

- The engine stays independent of Arduino, M5Stack libraries, SDL, MeshCore, radios and the firmware switcher. Platform code goes in `platform/` or `firmware/`.
- Build the abstractions the game needs now. No general-purpose game platform, scripting language, animation engine or rendering framework without a demonstrated need.
- TDD for understood behavior. Test failure and recovery paths for persistence. Persistence gets fault injection (torn and failed writes, corrupt reads) and a targeted mutation check: break each guarded condition in a scratch copy and confirm that a test fails.
- The engine library builds with `-fno-exceptions -Werror`. Don't allocate per frame.
- Pin toolchains and dependencies, and vendor single headers with provenance (`third_party/PROVENANCE.md`). Record firmware size and RAM use.
- Comments explain *why*: hardware behavior, constraints, trade-offs.

## Git

- Conventional Commits, small and atomic. Branches are `<type>/<slug>` until an issue tracker exists. Merge without squashing multi-commit work.
- Each parallel line of work uses its own worktree and branch, and the coordinator merges. Keep to your area (see the ownership table in docs/architecture.md).

## Documentation

- Update affected docs in the same change as the code.
- ADRs (`docs/adr/NNNN-slug.md`) only for decisions that are hard to reverse, surprising, and the result of a real trade-off.
- Research goes in `docs/research/` with provenance (date, versions, commits), reproduction commands and limitations.

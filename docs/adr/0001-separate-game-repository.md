# ADR-0001: The game lives in its own repository

- Status: Accepted (owner, 2026-12-10)
- Date: 2026-12-10

## Context

The game started as an initiative inside cardputer-lab, a public lab repository for firmware management, recovery and MeshCore work on the Cardputer ADV. The game has a different life cycle: an engine, a simulator, content written by non-programmers, assets, and eventually personal story material. It may be published later.

## Decision

- The game, its engine, its simulator, its content format and validator, its assets and its firmware live in this repository, with its own Git history.
- cardputer-lab keeps firmware switching, MeshCore work, the roro9stack research, and tooling that is useful to Cardputer development in general.
- A component moves to cardputer-lab only once a second, real consumer needs it. Nothing is made generic in advance.
- Personal material (names, photographs, personalized story and art) is never tracked. It lives in `private/`, which Git ignores, or outside the repository.
- The game firmware is standalone. Deploying it beside MeshCore under Launcher is cardputer-lab's concern. This repository records the requirements that deployment needs (see [`docs/deployment.md`](../deployment.md)).

## Consequences

- The game builds and tests without cardputer-lab, and without the firmware-switching work being finished.
- Requirements this repository has of the switcher (flash size, no data partition, no NVS writes) are written down here and passed on as notes, not as code dependencies.
- No remote exists yet. Creating one, and the license choice, are owner decisions before any publication.

## Update (2026-12-10)

The owner created the public repository [skwid138/tandem](https://github.com/skwid138/tandem), chose the project name Tandem (individual adventures may have their own names) and chose MIT for the original code and neutral example content. The history was reviewed for credentials, personal information and tracked artifacts, then published. Personal material stays out of the repository as decided above.

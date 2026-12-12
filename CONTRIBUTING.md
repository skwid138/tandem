# Contributing to Tandem

Thanks for your interest. This guide covers how work is proposed, made, tested and merged. How to build and run every check is in [docs/development.md](docs/development.md). Everyone taking part follows the [Code of Conduct](https://github.com/skwid138/.github/blob/main/CODE_OF_CONDUCT.md).

## Before you start

- **Open or find an issue first** for anything beyond a small fix. Issues hold the agreed scope; a pull request that changes direction or adds a large feature without one may be declined however good it is.
- **Questions and ideas** go in an issue too (`type/question`, `type/feature`).
- **Security problems** never go in a public issue: see [SECURITY.md](SECURITY.md).
- The engine is deliberately small. It grows only for a need the content has now: no general game platform, scripting language or rendering framework without a demonstrated need ([CLAUDE.md](CLAUDE.md), "Engineering").

## Making a change

- **Tests first.** For behavior that is understood, write a failing test, make it pass, then tidy up. A spike may come before tests when the behavior is unknown, but not into a pull request without them.
- **Test through public behavior**: the `Game` facade, the command lines, the validator's findings. No tests that only check a mock.
- **Failure paths count.** Saves and anything else that persists get fault-injection tests (torn and failed writes, corrupt reads), and their guarded conditions get a targeted mutation check: break each one in a scratch copy and confirm a test fails ([`engine/tests/mutation_check.py`](engine/tests/mutation_check.py)).
- **Engine constraints:** C++17, built with `-fno-exceptions -Werror` and strict warnings, no allocation per frame or per key, no wall-clock time or randomness in game rules. The engine never includes SDL, Arduino or device code; platform code lives in `platform/` or `firmware/` ([docs/architecture.md](docs/architecture.md)).
- **Dependencies are pinned.** A vendored library is updated on purpose, with its version, URL and hash in [third_party/PROVENANCE.md](third_party/PROVENANCE.md). Python tools are locked with uv (`uv.lock`).
- **Docs change with the code.** If a change affects behavior, a format, a command or a status, update the docs in the same pull request.
- **Comments say why**: hardware behavior, constraints, trade-offs. Not what the next line does.

## Commits and branches

- [Conventional Commits](https://www.conventionalcommits.org/): `feat:`, `fix:`, `docs:`, `test:`, `refactor:`, `chore:`, `ci:`, `build:`, with an optional scope (`fix(engine): ...`).
- Small and atomic: one logical change per commit, each one building and passing its tests where practical.
- Branch from `main` as `<type>/<issue>-<slug>`, for example `feat/2-adventure-library` or `docs/6-contributing`.
- Pull requests are merged with a merge commit, not squashed, so multi-commit work stays bisectable. Rebasing your own unpublished branch is fine; never force-push a branch someone else has reviewed without saying so.

## Pull requests

- Link the issue. Use `Closes #N` (or `Fixes #N`) only when merging fully completes the issue. Otherwise write `Refs #N`: a pull request that leaves hardware validation, further work or a decision open must not close its issue.
- GitHub reads a closing keyword right before an issue number even inside a negative sentence, so "this doesn't close #5" closes #5. Write "Refs #5" instead.
- State the change's validation in the four states the [README](README.md#status) keeps apart, and claim only what happened:
  - **implemented**: the code exists;
  - **automatically validated**: tests, builds and CI passed;
  - **interactively tested**: a person used it (in the simulator, say so);
  - **hardware-validated**: it worked on a real Cardputer ADV.
- A passing simulator, desktop test or firmware build is never evidence about the device. Hardware validation needs the hardware and is done or supervised by the maintainer; nobody writes firmware to a device as part of a pull request or in CI.
- CI must be green. It fails on any skipped test as well as a failing one; if your change adds an optional test, make sure CI can run it.
- Material technical claims in docs are labelled with their evidence: **[V]** verified against a primary source (cite it with a version or commit and a date), **[S]** secondary source, **[I]** inference, **[HW]** needs physical validation, **[?]** unresolved.

## Content and privacy

This repository is public, and the engine is meant for personal adventures. Keep the two apart:

- **Tracked content is neutral placeholder content.** No real names, photographs, personal story, dialogue or art, and nothing that identifies a player, in code, docs, tests, fixtures, screenshots, issues or pull requests.
- Personal material goes in `private/` (git-ignored; see [private/README.md](private/README.md)) or outside the repository.
- Images are git-ignored by default. A neutral image for the docs goes in `docs/images/` with how it was made ([docs/images/README.md](docs/images/README.md)).
- Look at your staged diff before every commit (`git diff --cached`). Secrets don't belong here either; CI runs a secret scan, but don't rely on it.

## AI assistants

AI-assisted contributions are welcome under the same rules. [CLAUDE.md](CLAUDE.md) is the working agreement for agents (and a useful summary for people); [CONTEXT.md](CONTEXT.md) is the glossary to use in code, docs and issues. You are responsible for what you submit: read it, run it and test it.

## License

By contributing, you agree that your contribution is licensed under the [MIT License](LICENSE), like the rest of the project.

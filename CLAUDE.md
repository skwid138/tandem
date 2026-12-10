# CLAUDE.md: agent instructions for Tandem

A portable cooperative adventure engine and game for the M5Stack Cardputer ADV, with a desktop simulator. Start with [README.md](README.md), [CONTEXT.md](CONTEXT.md) (use its terms), [docs/architecture.md](docs/architecture.md) and [docs/content-format.md](docs/content-format.md).

## Roles

The owner decides product and creative direction. The owner and an AI assistant write the real story, puzzles and art separately. The agent owns engineering execution of approved work. Propose new features or material scope changes before building them.

## Hard boundaries (owner approval required every time)

- Flashing, erasing or writing to any physical device, including read-only device sessions the hardware runbook stages for approval.
- Any RF transmission. This game uses no radio.
- Publishing: pushing branches and opening PRs only within the scope the owner authorized for the current round; never pushing to `main` directly (changes reach `main` through PRs the owner merges); releases, firmware binaries, new repositories, visibility or settings changes, and any upstream post.
- Force pushes, history rewrites, and anything else hard to reverse.
- Never disable, weaken or work around repository protections or required checks.

## Privacy

- Never track personal material: real names, photographs, personalized story, dialogue or art, or anything identifying the players. It goes in `private/` (git-ignored) or outside the repository. Tracked content is neutral placeholder content.
- Before every commit, inspect the staged diff.

## Evidence

- Label material technical claims: **[V]** verified against a cited primary source, **[S]** secondary source, **[I]** inference, **[HW]** needs physical validation, **[?]** unresolved. Cite URLs with versions or commit SHAs and a date.
- Keep four states apart: **implemented**, **automatically validated** (tests, builds, CI), **interactively tested** (a person used it in the simulator or on a device, and how far) and **hardware-validated** (a physical test on a Cardputer ADV passed). A simulator or a desktop test is never evidence about the device, and an owner smoke test is not a full playthrough.

## Engineering

- The engine stays independent of Arduino, M5Stack libraries, SDL, MeshCore, radios and the firmware switcher. Platform code goes in `platform/` or `firmware/`.
- Build the abstractions the game needs now. No general-purpose game platform, scripting language, animation engine or rendering framework without a demonstrated need.
- TDD for understood behavior. Test failure and recovery paths. Persistence gets fault injection (torn and failed writes, corrupt reads).

## Testing consequential logic

- **Conditional mutation checks** where correctness depends on a few important branches and predicates: in a scratch copy, invert a condition, remove a guard or introduce a plausible logic error, and confirm a test fails. Close real gaps with tests. Document equivalent mutants and why. Report killed, survived and equivalent counts.
- Where they apply in Tandem: puzzle locks and prerequisite conditions (`show_if`), wrong-answer behavior, flag and inventory transitions, literal and derived clue validation, adventure discovery and save isolation, error recovery, save corruption and interrupted writes, and the firmware's hardware-safety guards (link-time flash refusal, image and symbol gates, radio chip select, SD paths).
- **Deliberate-fault tests** for the safety gates: a deliberately broken build or input that the gate must reject.
- A mutation check covers the predicates it mutated, not the program's correctness. No mutation tooling, no score targets, and no use on routine low-risk changes. Keep the fast feedback loop fast, and spend the expensive checks on consequential changes.
- The engine library builds with `-fno-exceptions -Werror`. Don't allocate per frame.
- Pin toolchains and dependencies, and vendor single headers with provenance (`third_party/PROVENANCE.md`). Record firmware size and RAM use.
- Comments explain *why*: hardware behavior, constraints, trade-offs.

## Git and GitHub

- Remote: [github.com/skwid138/tandem](https://github.com/skwid138/tandem) (public, MIT). GitHub issues hold approved scope, priorities (`priority/*`, `status/*` labels) and progress.
- Conventional Commits, small and atomic. Branch from `main` as `<type>/<issue>-<slug>`, e.g. `feat/2-adventure-library`. Merge via PR without squashing multi-commit work, so history stays bisectable.
- Link PRs to issues with `Refs #N`. Use `Closes #N` or `Fixes #N` only when merging fully satisfies the issue; never while hardware validation, further implementation or an owner decision is pending. Check each PR's base branch, especially for stacked PRs.
- Keep issues accurate: tick acceptance criteria and the definition of done with evidence links (PR, commit, CI run, hardware log), and don't close a hardware-dependent issue because code builds.
- Each parallel line of work uses its own worktree and branch, and the coordinator integrates. Keep to your area (see the ownership table in docs/architecture.md).

## Review

Risk-based and adversarial. Routine low-risk changes get a self-review. Engine rules, persistence, the content format, firmware, safety gates and recovery procedures get independent reviewers, each with one distinct lens (tests, embedded correctness, security and privacy, product and authoring, docs and reproducibility), all on the same snapshot without shared findings. Verify each finding before acting, fix the substantive ones with targeted tests, and record outcomes in `docs/reviews/` and the PR.

## Completion reports

At the end of each meaningful development round, report under these headings:

1. **Summary:** accomplishments, current state, important findings, blockers.
2. **Repository state**, for every affected repository: path and remote URL, branch and exact HEAD, relevant worktrees, working-tree cleanliness, local and remote publication status, relevant commits, merges and branch changes.
3. **Implementation and decisions:** important changes, architectural rationale, autonomous decisions, deviations from the agreed plan.
4. **Verification and independent reviews:** exact tests and builds, pass/fail/skip counts, conditional mutation and deliberate-fault results, reproducibility and artifact digests, review findings, fixes and remaining concerns. Keep implemented, automatically validated, interactively tested and hardware-validated apart.
5. **Documentation:** exact paths of files created, updated or archived (ADRs, roadmap, decision log, coordination notes).
6. **Recommended attachments for review:** exact path or public commit link, why it is useful, priority, and whether it needs sanitizing. List unpublished research and private planning material separately. Never recommend sharing credentials, private keys, raw flash backups, MeshCore identities or unnecessary personal information.
7. **GitHub activity:** issues, comments, branches, PRs and releases, with links.
8. **Hardware state:** the actual physical device state, authorized actions, evidence collected, outstanding validation, recovery prerequisites.
9. **Outstanding decisions and approvals:** what genuinely needs the owner, with a recommendation, trade-offs and the authorization required.
10. **Next steps and stop conditions:** prioritized recommendations, and the boundary between autonomous work and work needing approval.

For substantial rounds, also keep a dated consolidated handoff in the owner's private planning folder, outside this repository. It points to the roadmap and decision log rather than competing with them.

## Documentation

- Update affected docs in the same change as the code.
- ADRs (`docs/adr/NNNN-slug.md`) only for decisions that are hard to reverse, surprising, and the result of a real trade-off.
- Research goes in `docs/research/` with provenance (date, versions, commits), reproduction commands and limitations.

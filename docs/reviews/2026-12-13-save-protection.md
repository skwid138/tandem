# Review: keeping save files a newer version may have written (2026-12-13)

- **Snapshot:** the change's first three commits, up to "test(engine): name the junk save files a test captures, not their bytes". The reviews ran on the same changes on `911f512`; commits are named by subject, not id.
- **Change:** a record of a later save format, or a file over the record limit, is kept rather than treated as holding nothing ([ADR-0004, amendment of 2026-12-13](../adr/0004-save-slots.md#amendment-2026-12-13-files-a-newer-version-may-have-written-are-kept)).
- **Reviewers:** two independent reviewers, one lens each, on the same snapshot without shared findings:
  - **B1:** persistence correctness and embedded safety;
  - **B2:** tests, documentation and the player's view.
- **Verification:** every finding was checked before acting, by a test written for it that failed first.

## Outcome

- **The core protection held.** No path let `save()` write over a kept file, and no older record loaded beside one.
- **The findings were about informed consent.** A restart could still replace a newer version's file without its confirmation saying so. Both reviewers found the main case independently.
- **Fixes:** "fix(engine): the save protection after review: name, confirm and clear kept files" (code, tests, docs) and "test(engine): mutants follow the save protection's review fixes" (mutants).
- **After the fixes, measured on `911f512`:**
  - engine 314/314, CTest 15/15 (22/22 with the simulator), ASan/UBSan 13/13;
  - the model test, 30,000 seeds × 150 steps, clean;
  - the mutation check: 195 of 198 killed, 0 survived, 3 equivalent (L6, M10b, K1).

| # | Finding | Severity | Verified | Disposition |
|---|---|---|---|---|
| B1-1, B2-2 | With slot 0's read failing and a kept file in slot 1, the error and Restart's confirmation named only slot 0, and the restart replaced the newer record | important | **yes**, a game-level test failed first | **Fixed:** a kept file is named before a failed read. Tests in both slot orders |
| B1-2 | The confirmation is built before the restart remounts the card. With a stale mount, the remount revealed a later record the confirmation never mentioned, and wrote over it | important | **yes**, with `RemovableStorage` (a test failed first) | **Fixed:** a restart from the saves error writes nothing when, after the remount, a kept file is there that its confirmation didn't warn of. The error shows what is there ("Nothing was done: …"), and the next confirmation warns. Scoped to the menu's confirmed Restart; the simulator's reset key is unchanged |
| B2-1 | Mutant F1 (`if (false)`) didn't compile (`kept` set but unused, `-Werror`) | important | yes (the harness said so too) | **Fixed** ("test(engine): mutant F1 compiles"): `kept > 2`, killed by 12 cases including the model |
| B1-3 | A write that reported success but left a later record in place counted as clearing it: the restart reported done, and the next open held the role | minor | **yes** (a test failed first) | **Fixed:** not cleared while a later format's record is there |
| B1-4, B2-3 | After a restart that failed, `problem()` still described the open before it, so the next confirmation could warn of a file already replaced | minor / nit | yes | **Fixed:** a restart clears `problem()`; B1-2's check re-reads before the next restart writes |
| B2-4 | Surviving hand mutants (the oversized warning dropped; the warning for any problem; `open()` not resetting `problem()`) and uncovered scenarios (kept beside torn or corrupt records, a kept file in slot 0 with slot 1 failing, a failed restart beside a kept file) | minor | yes | **Fixed:** tests for each; mutants F9b, F13, F14, F14b, F15 and F16 added |
| B2-5 | README counts stale | minor | yes | **Fixed** after the final mutation run |
| B1-5 | A FAT size field damaged past 4,096 now holds the role, where the other slot loaded before | nit | [I] | **Documented** in the amendment's "fail closed" list |
| B2 nit | The ADR cited earlier research for withdrawing versioned save paths without a source | nit | yes | **Fixed:** the ADR states the reason itself |
| B2 nit | The ADR said the check refuses a kept file "in the slot a save would replace"; it refuses one in either slot not agreed to | nit | yes, from `unchanged()` | **Fixed** |
| B2 nit | `save.hpp` said "only restart() replaces them"; a consent already applied (U4) does too | nit | yes | **Fixed** |
| B2 nit | `authoring.md`, `architecture.md` and the README didn't say the warning is from the error screen; a Restart in play writes over whatever the slots hold (C2) | nit | yes | **Fixed** |

## What held, as the reviewers checked it

- **`open()`:** the kept check returns before any consent. `consent_`, `problem_` and `unreadablePath_` are reset first.
- **`unchanged()`:** refuses a kept file in either slot, and the own-write exemption can't pass one. U4's agreed slot is skipped, as documented.
- **No other path writes:** apart from `restart()`, nothing writes without `unchanged()`. A reload that keeps progress in memory never reopens the slots.
- **`isLaterSaveFormat`:** no prefix of a current record, padded or not, counts as later, so a torn current record can't lock the role (G1 holds, apart from the documented corruptions).
- **The device side:** `SdStorage::read` checks the size before allocating, so an oversized file costs no RAM. Every slot read passes the record limit.
- **The model test's I5:** sound. It catches F1, F2, F3, F5, F7 and F8 on its own.
- **The player's view:** both errors fit the 39-column screen in 4–5 lines, and "Use the save that can still be read" is never offered beside a kept file.

## Remaining concerns

- **Desktop only.** No SD card, no device [HW].
- **The documented limits.** A Restart in play writes over a newer version's file put on the card mid-game (C2, [#15](https://github.com/skwid138/tandem/issues/15)). A slot the player agreed to replace is replaced whatever it later holds (U4). Builds from before this amendment protect nothing.
- **Fail closed:** a version digit or a FAT size damaged into a later-looking file holds the role. The way out is Restart this role, after its warning.

# Review: freeing what was made for a role when the player leaves it (2026-12-20)

- **Snapshot:** the change's first three commits, up to "test(engine): compare with the screen before any role was chosen". Commits are named by subject, not id.
- **Change:** `leave()` frees the role's state, what its save slots keep of it (`SaveSlots::close()`) and the question that let the player leave ([#31](https://github.com/skwid138/tandem/issues/31)). Before, they were kept until the next role started. Tests count the live allocations through a counting global operator new.
- **Reviewers:** two independent reviewers, one lens each, on the same snapshot without shared findings:
  - **E:** engine and embedded correctness;
  - **T:** tests.
- **Verification:** every finding was checked before acting. Where a fix followed, a test written for it failed first.

## Outcome

- **No behaviour change.** E traced every path after `leave()`: nothing reads the released state, slots or question before the next role opens them again. `close()` resets what `open()` resets, and also the last save failure, which a new role whose first save check failed used to report as the previous role's.
- **The findings were about completeness.** Both reviewers found allocations that still outlived a role, mostly on recovery paths, and releases no test could see because short ids live inside the string object.
- **Fixes:** "test(engine): keep operator new's alignment behind the size header" (T-1) and "fix(engine): leaving a role also frees its id and the save it could play on from" (the rest).
- **After the fixes** (Apple clang, libc++; the Linux GCC job in CI covers libstdc++):
  - engine 371/371 in both role sources, TOML and compiled packages;
  - CTest 16/16 (simulator off), and 14/14 under ASan and UBSan;
  - the mutation check: 265 of 268 killed, 0 survived, 3 equivalent (L6, M10b, K1). H1–H10 and X1 are also each killed in both role sources on their own.

| # | Finding | Severity | Verified | Disposition |
|---|---|---|---|---|
| T-1 | The size header was `alignof(max_align_t)`, 8 bytes on Apple arm64, so every block from the replaced operator new was 8 bytes off the 16 that `__STDCPP_DEFAULT_NEW_ALIGNMENT__` requires. UBSan aborts in doctest's own state. No CI job would see it: the sanitizer job runs on x86-64 Linux, where both are 16 | high | **yes**, the sanitizer build aborted locally before the report | **Fixed:** the header is `__STDCPP_DEFAULT_NEW_ALIGNMENT__` bytes |
| E-4, T-2 | After a saves error, the copy of the save the player was asked to play on from (`Game`'s `consent`) was never freed | medium | **yes**, a test failed first | **Fixed** in `leave()`. The test compares the same error exit with and without the question |
| T-2 | `carried.reset()` in `leave()` had no test: with the slots now closed on leave, progress left behind can't come back, so only memory shows it (mutant X1 survived) | medium | **yes**, the full mutation check | **Fixed:** a test leaves an error with progress held only in memory, and kills X1 |
| E-2 | A role id longer than the string keeps inline (15 bytes in libstdc++; ids may have 32) kept its buffer: `chosenRole = options.roleId` | low | **yes**, a test failed first | **Fixed:** swapped, like the other strings |
| E-5, T-3 | Most of `close()` was untested: the ids, the unreadable slot's path and the record to agree to are short in the example, so their releases freed nothing a count could see | low | **yes**, removing each survived | **Fixed:** a `SaveSlots` test with ids at the 32-character limit, after an unreadable slot and after a save. Mutants H6–H10 |
| T gap | The unsaved-progress question was tested only through "Choose another role" | low | yes | **Fixed:** both exits |
| E-1 | The screen's row buffer is reserved for 128 rows and grows for a longer screen. It keeps that capacity after the role | medium | yes, by reading (`kReservedLines`: "a longer one grows the vector once") | **Documented, not changed:** a buffer grown once for the longest screen, by design, so nothing allocates per frame. Changing it is outside #31's scope. Whether long screens matter on the device is [HW] |
| E-3 | The same for the action list, reserved for 16 | low | yes, by reading | **Documented**, as E-1 |
| T-2 | The error screen's own texts (`error`, `errorDisplay`, and probably the restart and retry notices) outlive the role until the next error replaces them | low | **yes** (the two survivors of the saves-error exit) | **Documented, not changed:** each holds only the latest message, string views point into them while they are shown, and they lie outside the play paths #31 covers. The tests compare the error exits with each other |
| T-4 | README mutation counts stale | low | yes | **Fixed** after the full mutation check |
| T note | The over-aligned (`align_val_t`) forms aren't replaced, so such allocations would go uncounted | nit | yes | **No change:** the engine makes none |

## Found before the reviews

- **A baseline that masked the state:** the first tests took their baseline after a warm-up round, so a kept state had the same shape before and after, and mutant H1 survived two of the three. The baseline is now taken before any role is chosen ("test(engine): compare with the screen before any role was chosen").

## What held, as the reviewers checked it

- **Every exit:** `leave()` is reached from "Choose another role" and "Choose another adventure", directly when progress is saved and through "Leave without it?" otherwise. Every screen after it rebuilds its rows before reading them, so no row points into the freed question.
- **Recovery after leaving:** "Use the save that can still be read", Restart and reload all open the slots again first, and the play-on question copies the slots' consent when it is shown.
- **Both libraries:** vectors free on move-assignment in libstdc++ and libc++, and `std::string().swap(x)` frees in both. libstdc++ keeps a string's buffer when a shorter one is assigned or moved in [I, from its source; the device's library].
- **The tests:** every half pins its role source and checks which one served the role, also under `TANDEM_ROLE_SOURCE=package`. The resume really resumes, the question really appears, and no storage double or doctest allocation between two counts was found.

## Not covered

- **The device:** whether freeing these steadies the largest free block across role switches is [HW], for the hardware stages of #26.

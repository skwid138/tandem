# Post-merge hardware readiness (2026-12-12)

After PR #14 merged as `e3cae1a`, the owner made a verified full 8 MiB factory backup of the new Cardputer ADV a prerequisite to its first flash write. This round adds a small check for that, makes the runbook use it before every write, records where the one PlatformIO installation lives, extends the physical test plan (stage 5e), and audits what the documentation says about the current state. Nothing has run on a device.

Labels: [V] verified here, [I] inference, [HW] needs the device.

## What changed

- **`firmware/cardputer/scripts/factory_backup.py`.**
  - `verify`, after stage 1's `read-flash 0 ALL`, creates the backup record only if all of these hold:
    - the image is exactly 8,388,608 bytes;
    - its partition-table sector is the one `identify` read;
    - the evidence is outside any Git work tree;
    - esptool is 5.4.0;
    - the device is still the target;
    - `verify-flash` matched;
    - the image didn't change.
  - `require` runs before every write and reads only files.
- **`device_gate.py`** finds esptool through `PLATFORMIO_CORE_DIR`. Before, it looked only in its own checkout's `.cache`, so from any other checkout every gate call exited 3.
- **The runbook:**
  - stage 0 lists what must be ready for stage 1;
  - stage 1 backs up and verifies in one chain;
  - every write runs `backup_ok` after the gate and logs to a timestamped file;
  - the evidence lives outside any checkout (`EVROOT`);
  - stage 2 and stage 1 have rerun blocks that keep failed attempts and refuse after a success;
  - `BK` lets a later session check session 1's backup where it is;
  - the public factory demo restore is distinguished from an exact-device restoration, which isn't authorized;
  - the backup holds no eFuses and no status register.
- **The plan:**
  - stage 5e covers both reference adventures and both roles, literal and derived answers, library return and resume, and a restart that touches only its own role;
  - stage 5c is split into a powered-off part and the deferred powered-card part;
  - "switch off" means power fully off;
  - the stale waiver line is gone.
- **Documentation audit:**
  - sizes and digests at `e3cae1a`, Mac and CI;
  - the owner's simulator audio smoke test;
  - the ruleset (ten required checks, including `firmware gate`, since 22:58Z) and measured CI;
  - CodeQL;
  - the menu's Continue item;
  - `TOOLS` for the shared installation.

## Verification before review (`4efb6e9`)

- **Scripts:** 41 backup tests; device gate 67, SD card check 37, card manifest 21, status summary 35, image check 18, engine guard 15.
- **Mutation check of the backup check:** 24 mutants, 23 killed, one equivalent. Four first survived and were killed by added tests.
- **Runbook:** all 39 blocks parse in zsh and bash. Setup through stage 3, and the failure paths, ran in an interactive `zsh -f` from a scratch clone against a fake device; the real esptool ran `version` and `merge-bin`. The dry run found two defects, both fixed before review:
  - a refused write chain tailing an earlier attempt's `Hash of data verified.`;
  - a retry block that moved a verified image.
- **Host:**
  - CTest 22/22; engine 295 cases; firmware host tests 84; validator 254.
  - Clue mutation check, re-run on this tree: 44 killed, 1 equivalent, both canaries survived.
  - A scripted headless run of stage 5e's scenario with a disposable save root. It found that a restart can change one save file or two (a role that saved once has only `slot0`), and that the menu starts with Continue.
- **Firmware:** `e3cae1a` built clean in a worktree and in a clone, each with no PlatformIO installation of its own. Both builds are byte-identical (`firmware.bin` and `firmware.elf`, both environments), and the guard named each checkout's own engine.

## Independent review of `4efb6e9`

Two reviewers, one lens each, on the same frozen snapshot, without shared findings:
- **A:** the safety tooling's correctness and its tests;
- **B:** the runbook's operational safety, documentation accuracy, reproducibility and privacy.

Neither found a blocker. Each finding was checked against the code or reproduced before it was fixed.

| ID | Finding | Severity | Verdict | Fix |
|---|---|---|---|---|
| A1 | `require` accepted `"version": true` (`True == 1`), and no test covered the version | minor | **Accepted**, reproduced | int `version` 1 only; tests |
| A2 | `require` checked seven fields: a hand-made record, or one whose verification named another device, passed | minor | **Accepted**, reproduced | the method and `device_at_verification.macs == [mac]` required; tests |
| A3 | The boolean-length test didn't exercise the type check | minor | **Accepted** | a float-length test |
| A4 | The reviewer's 32 probe mutants: 9 equivalent, 3 untested predicates (version, int type, the port's existence) | minor | **Accepted** | tests added; the harness now has 36 mutants, 35 killed, 1 equivalent |
| A5 | The default esptool follows `PLATFORMIO_CORE_DIR`; nothing checks which version ran | minor | **Accepted** | `verify` refuses an esptool other than 5.4.0 before any device contact, and records its path and version. The gate still parses fail-closed and isn't changed |
| A6 | "Another device" was claimed for the table check, but every new ADV has the same factory table | nit | **Accepted** | wording; the MAC and `verify-flash` are named as the binding |
| A7 | An unwritable folder gave a traceback and exit 1 | nit | **Accepted** | exit 4, "nothing was recorded"; a test |
| A8 | No test covered a device-check failure during `verify`, or no esptool call on an unset port | nit | **Accepted** | tests |
| A9 | `load_target` read the target record twice | nit | **Accepted** | read once (`device_gate.target_mac`) |
| A10 | The record's device report could read as part of the backup | nit | **Accepted** | `device_at_verification`, and `image_holds` says what the image doesn't hold |
| B1 | The backup lived in `private/` inside a checkout. Plain `git worktree remove` (no `--force` needed when only ignored files are left) or `git clean -x` would delete it, and every later write would then refuse | important | **Accepted**, reproduced by the reviewer with git 2.56.1 | `EVROOT` outside any checkout, checked when the folder is created; `verify` and `require` refuse a work-tree path; a second copy recommended |
| B2 | The backup was tied to one `$EV`, but the runbook sent a failed stage 2, and later sessions, to new evidence folders | important | **Accepted** | stage 2 rerun in the same folder (failed files moved aside); `BK` points `backup_ok` at session 1's backup for later sessions |
| B3 | The plan still said the backup was waived | important | **Accepted** | updated |
| B4 | `development.md` said nine required checks; the owner added `firmware gate` at 22:58Z, before the commit | minor | **Accepted**, confirmed in the ruleset's history | ten checks; the old rationale labelled |
| B5 | In stage 1, `exit 1` alone was read as "earlier files", but esptool exits 1 on a serial error | minor | **Accepted** | both meanings, with what to check |
| B6 | The merged-image size was stale (0xBD000) | minor | **Accepted** | 0xC0C20 at `e3cae1a` |
| B7 | Follow-up lines wrote stage-named evidence after a failure: stage 3's status register, stage 4's `card-before.txt`, a re-run of stage 2's build | minor | **Accepted** | gated on the success they follow |
| B8 | The plan's "switch off" didn't mean power off under USB power, and stage 2 inserted the card while powered | minor | **Accepted** | precondition 4 and a definition for all stages; stage 2 powered off |
| B9 | The Mac reproducibility claim for `e3cae1a` rested on one build | minor | **Accepted** | a second clean build at another path, byte-identical; now [V] |
| B10 | The mutation results and the new dry run had no record outside a commit message | minor | **Accepted** | this record; `embedded-platform.md` |
| B11 | The recovery path re-ran stage 1's port blocks, overwriting their files | minor | **Accepted** | its own timestamped recovery folder |
| B12 | Nits: incomplete placeholder list; "empty" folder; stage 5e and `-2` card records; the guard lines not in stage 2's evidence; a stale firmware README sentence | nit | **Accepted** | each fixed |

## Verification after the fixes

- **The backup check:** 53 tests. Mutation check: 36 mutants, 35 killed, one equivalent (M18: a record whose MAC is malformed can never equal the target's validated MAC, so the comparison refuses it anyway).
- **Other script tests:** unchanged and passing (67, 37, 21, 35, 18, 15).
- **The runbook:** 42 blocks parse in zsh and bash. The dry run was repeated with the new blocks:
  - an `EVROOT` inside a checkout stops before any evidence folder exists;
  - stage 2's build block and failed-build block both refuse after a success;
  - the recovery port blocks write to their own folder;
  - the earlier paths still hold;
  - one more defect, found by this rerun and fixed: log names from the time alone collide within a second, so a refused write could still show the earlier success. Each write's log is now a unique, empty `mktemp` file.

## Limits

- **Fakes, not the real thing:**
  - every device-facing check ran against a fake esptool that prints what v5.4.0's source prints [V source, tag `f3272c0`];
  - whether the real tool and chip produce exactly that output is [HW];
  - the dry run used fake `/dev` ports and no disk.
- **Not proven:**
  - that the factory flash of a real unit verifies on the first read [HW];
  - how long the read takes [HW].
- **CodeQL:** the alert in vendored doctest is not settled [?]; it is test-only code.

## Final review (2026-12-12): H1–H4, and the independent review of the fixes

An external review of PR #16 at `5c5a315` found four items. The owner approved a narrow follow-up on the same branch. Each finding was verified before it was fixed.

| ID | Finding | Verified | Fix |
|---|---|---|---|
| H1 | The work-tree check used `os.path.abspath`, which keeps symbolic links | **Reproduced:** an evidence root through a symlinked folder into a checkout's `private/` passed, and `verify` recorded the backup there. Git itself resolves the link (git 2.56.1), so the runbook's Git check caught it; the script didn't | `d5d3556`, then `b8e3baf` (below) |
| H2 | `verify` checked the image and the record, `require` only the image | **Confirmed:** neither checked the target record; `require` passed a record inside a checkout | Both check all three files; `require` first, wherever each is, so a later session's copy of `target.json` and session 1's backup (`BK`) are both covered (`d5d3556`) |
| H3 | "Refuses forged records" overstated the check | **Confirmed:** a consistent hand-made record passes | Wording in the PR, the runbook and the script; the trusted-operator assumption in `SECURITY.md`; a characterization test (`d229f4c`) |
| H4 | The runbook recommended a second copy of the evidence and also said never to copy the backup | **Confirmed** | One policy: the original stays where it is, for every later session (`BK` names it); a verified second copy on other storage is encouraged; a block makes and verifies it (`41dc043`) |

**Before review (`1e6e70e`):** 64 backup tests; a mutation check of the location predicates (14 mutants, 13 killed, one equivalent); the copy block dry-run in an interactive `zsh -f` (it found that `${EV:?}` inside `$(...)` didn't stop the line; fixed); 43 blocks parse.

Committed after that snapshot, so not in it: the documentation audit's corrections (the owner's approval to repurpose the lab's former 16 GB card after its verified migration; `firmware gate` as a required check; `91fdd8e`).

### Independent review of `1e6e70e`

Two reviewers, one lens each, on the same frozen snapshot, without shared findings: **A**, the safety tooling and its tests; **B**, the runbook's operations, documentation accuracy, reproducibility and privacy. Neither found a blocker. Each finding was reproduced or checked before it was fixed.

| ID | Finding | Severity | Verdict | Fix |
|---|---|---|---|---|
| A1 | No test of the target record or the backup record as a symbolic link into a checkout; a mutant resolving only the parent folder survived | important (tests) | **Accepted**, the code was right | a test (`b8e3baf`) |
| A2 | No test with relative paths; a mutant dropping `abspath` survived | minor | **Accepted** | a test run from inside a checkout (`b8e3baf`) |
| A3 | A path that runs through a checkout by way of links (`ext/hop` → `checkout/sub`, `checkout/sub/out` → the evidence) passed `require`: neither the path as written nor where the files are was inside | minor (fails safe: the files were outside) | **Accepted**, reproduced (exit 0) | the rule is now every folder the path passes through, each leading part with links resolved, and its parents; it subsumes both earlier checks (`b8e3baf`) |
| A4 | `Path.exists` raises on an unsearchable folder before Python 3.13 and returns False after, so the exit code differed by version | nit | **Accepted** | `os.path.exists` (`b8e3baf`) |
| A5 | The order "location first" in `require` was untested | nit | **Accepted** | a test; the harness's R6 (`b8e3baf`, `53d8d19`) |
| A6 | The test name "minimal hand-made record is refused" suggested hand-made records are refused | nit | **Accepted** | renamed; the characterization test makes all three files from nothing, and they pass (`b8e3baf`) |
| A7 | Not seen: a work tree whose `.git` lives elsewhere (`GIT_DIR`, `core.worktree`, a bare repository managing the home folder); Git's check here misses it too | note | **Accepted** as a limit | documented. None on this Mac (checked 2026-12-12) |
| B1 | A `COPY` inside or beside the original was accepted: `COPY=$EV` nested a second image in the original, and a copy under `hardware-session-1` matched the window block's `2*` and became `EV` | minor | **Accepted**, reproduced by the reviewer | `COPY` must be on another volume than the original (`/usr/bin/stat -f %d`); copies are named `copy-of-<session>-<time>` (`c295bf6`) |
| B2 | The copy block's `! git rev-parse` passes on any Git error: in a checkout Git won't open (dubious ownership), the raw image and `target.json` were copied in as untracked files that `git add -A` would stage | minor | **Accepted**, reproduced (`GIT_TEST_ASSUME_DIFFERENT_OWNER=1`) | `factory_backup.py outside`, the backup check's own rule without Git, before copying; Git's check kept (`c295bf6`) |
| B3 | An `EVROOT` reached through a link in a checkout passed the evidence-folder block; `verify` refused only after stage 1's read | minor | **Accepted** | `outside` in the evidence-folder block, before anything is created (`c295bf6`) |
| B4 | Only `COPY` had to be unsynced; `EVROOT` holds the same backup | minor (privacy) | **Accepted** | `EVROOT` not synced or shared (this commit) |
| B5 | The copy brings an external disk into the session; stage 4 erases an external disk and wants no other attached | minor | **Accepted** | eject the copy's disk until stage 11 (`c295bf6`) |
| B6 | The placeholder list lacked `COPY` | nit | **Accepted** | added |
| B7 | The final review's results were only in the runbook; the research record's block count for the factory backup round was wrong (42; it was 39); no reproduction command for the mutants | minor (provenance) | **Accepted** | this section; the research record; the harness (`53d8d19`) |
| B8 | `SECURITY.md` named the whole scripts folder (it also holds the build gates), and "files they describe" and "esptool output" were loose | nit | **Accepted** | the five scripts named; "files and devices"; "inputs" |
| B9 | An unquoted `COPY` with a space failed silently and reused an earlier `COPY`; the copy's path was printed even when nothing was copied | nit | **Accepted**, reproduced by the reviewer | quoted placeholder; the path printed only on success (`c295bf6`) |
| B10 | "Layers, each enough alone to stop a write" contradicted layer 6 | nit | **Accepted** | reworded |
| B11 | "Then make the second copy" read as a required step | nit | **Accepted** | "if you can" |
| B12 | `zsh -n` exits 1 without a message on any line with `!`, so "parses" must be judged by messages | nit | **Accepted** | stated in the dry-run note |

**Targeted re-check of the fixes (`06956d3`, reviewer B):** B1–B12 resolved, no blocker; five more, all accepted and fixed in the next commit:

| ID | Finding | Severity | Fix |
|---|---|---|---|
| B13 | An unset `BACKUP` gave `exit 1` (`python3 -I ""` runs the current folder's `__main__`, or fails), not the documented `exit 2`; an unset `EVROOT` passed `outside` as `/hardware-session-1` and stopped only at `mkdir` | minor (failed closed) | `${BACKUP:?…}` and `${EVROOT:?…}` in both blocks, as for `PORT` |
| B15 | `stat -f %d` reads a symbolic link's own volume, not its target's: a link to an external folder was refused, and a link on another volume back to the original would pass | minor | `stat -L` |
| B16 | "Another volume" isn't "another disk": a second APFS volume of the same disk, or a disk image on it, passes | minor (docs) | the runbook says to use an external disk and what the check can't tell |
| B17 | "before creating anything": Git's check runs after `mkdir -p` | nit | "before creating the session folder" |
| B18 | `91fdd8e` was listed in the reviewed snapshot; it came after | nit | moved |

**Targeted re-check of the fixes (`06956d3`, reviewer A):** A1–A6 closed in code and tests, no new false refusals (75 tests on 3.9.6, 3.14.10 and 3.15.2; edge cases: missing final parts, a deleted current folder, a current folder deeper than `PATH_MAX`, `/`, loops and dangling links). Five more, all verified and accepted:

| ID | Finding | Severity | Fix |
|---|---|---|---|
| A8 | The harness never ran the unmodified copy: with a failing suite (a TMPDIR inside a checkout) every mutant, even a no-op, showed "killed" and it exited 0 | important | it runs the unmodified copy first and stops with `BASELINE FAILING` (exit 2) unless it passes; shown with a TMPDIR inside a fake checkout |
| A9 | Nothing pinned "`..` taken after the links": a mutant collapsing `..` first survived | minor (tests) | a test: through a link into a checkout and back out by `..` is refused; `..` after a link elsewhere, landing beside a checkout, passes; mutant G10 |
| A10 | Nothing pinned that a checkout's own root is refused by `outside`: a mutant skipping the last folder's own `.git` survived | minor (tests) | a test (the checkout itself, a link to it); mutant G11 |
| A11 | `outside -h/x`, `-hfoo` or `--help` printed help and exited 0, checking nothing; `outside ""` judged the current folder | minor (the runbook passes absolute paths) | `outside` takes absolute paths only and has no options (usage error, exit 2); mutants O3, O4 |
| A12 | Nothing pinned `os.path.exists` over `Path.exists` | nit | a test with a folder that can't be searched (exit 1, not 4); it kills that mutant on Python before 3.13, and the harness marks it equivalent from 3.13 |

Not verified by either reviewer (no disk operations allowed): `cp -p` and `diff -r` on an exFAT or FAT disk (the runbook marks it [?]; APFS is the tested case), and whether macOS ignores ownership on the copy's disk [I].

### After the fixes

- **The backup check:** 79 tests, all passing on Python 3.15.2 and on the macOS system Python 3.9.6. The reviewer's four probes (both records as links, relative paths, the path through a checkout by way of links, a fabrication from nothing) are among them.
- **Mutation check of the location rule**, reproducible with `python3 -I firmware/cardputer/scripts/mutate_factory_backup.py` (about two and a half minutes; not in CI). It first requires the unmodified tests to pass. 27 mutants of `git_work_tree`, `location_problems` and the location checks of `verify`, `require` and `outside`: on Python 3.15.2, 25 killed and two equivalent (V5: `verify` skipping the location reasons when the image already has a problem refuses either way, with fewer reasons; G12: `Path.exists` answers as `os.path.exists` from Python 3.13). On the macOS system Python 3.9.6: 26 killed, one equivalent (V5); G12 is killed there by the test with a folder that can't be searched. A mutant whose tests can't run counts as broken, not killed; the harness's first run had one such (its own replacement left a stray indent), fixed before these results.
- **The runbook:** 43 blocks parse in zsh and bash (judged by messages). The evidence-folder and copy blocks ran as written in interactive `zsh -f` and bash: refusals for an `EVROOT` through a link into a checkout and one in a checkout Git won't open, before anything was created; a `COPY` on the original's volume, `COPY=$EV` and the placeholder stopped with nothing copied. The volume comparison ran only where it refuses (one volume in the scratch area); with it substituted, a copy, a folder with a space, an unopenable checkout and a link through a checkout (refused before copying) and `EV` unset behaved as written.
- **Other script tests:** unchanged and passing (67, 37, 21, 35, 18, 15).

### Limits

- Fakes, not the device: as above. Nothing here ran on a Cardputer or against a real disk [HW].
- The location rule looks for a `.git` file or folder; work trees configured otherwise (A7) are not seen.
- The copy block's volume check proves only "another volume", not another physical disk; an external disk is what protects against losing this Mac's.

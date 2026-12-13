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

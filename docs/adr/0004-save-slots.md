# ADR-0004: Saves use two alternating slots with a checksum, not rename

- Status: Accepted (2026-12-10, after the review rounds). Physical durability on an SD card is still [HW].
- Date: 2026-12-10
- History: Proposed earlier on 2026-12-10, "to be confirmed by the SD-card filesystem research (`docs/research/`), and never by desktop tests alone". The research confirmed the FAT behavior from source and amended the layout; see [Amendments](#amendments-2026-12-10). Review round 4 amended how the slots treat what the game doesn't know about; see [Amendments, review round 4](#amendments-2026-12-10-review-round-4).

## Context

Each device saves one role's progress on the SD card. Power can be lost at any moment: a flat battery, the power switch, the card pulled out. A save must never leave the player with nothing when a previous good save existed.

The usual desktop pattern, writing a temporary file and renaming it over the old one, relies on rename atomically replacing an existing file (POSIX). FAT on the ESP32 goes through FatFs. FatFs's `f_rename` is believed to fail when the destination exists [S/I, to verify against the ESP-IDF VFS and FatFs sources]. If so, the pattern becomes "delete, then rename", and that leaves a window with no save at all.

## Decision

- Each role has two slot files, `<adventure>/slot0/<role>.sav` and `<adventure>/slot1/<role>.sav`, relative to the saves `Storage` root. The platform chooses that root: `/tandem/saves` on the SD card, and one directory per simulated player on the desktop. The slots sit in separate directories, so their directory entries never share a directory sector. A torn write of that sector, while a file is closed, then can't damage both slots at once [I; ESP-IDF v5.5.5 FatFs source, embedded research]. (Corrected 2026-12-10: this sentence first said "FAT sector". The two files can still share a sector of the FAT itself; see the residual risks.)
- A save record is text: a format line, a sequence number, the adventure and role, the scene, the flags and the items, then a CRC-32 over everything before it.
- **Saving** overwrites the slot that does *not* hold the newest valid record, with the sequence number one higher. (Amended in review round 4, [R2](#nothing-is-written-over-slots-that-changed-r2): first it reads both slots again, and writes nothing unless they still hold what the game loaded or last saved.)
- **Loading** reads both slots, keeps those that parse, have a matching CRC, a known format and the right adventure and role, and uses the one with the higher sequence. If neither is valid, the role starts fresh, and the screen says so if a save file existed. (Amended 2026-12-10, #1: if a slot's read *fails* and no slot is valid, the role doesn't start fresh; see [Unreadable slots fail closed](#unreadable-slots-fail-closed-2026-12-10-1). Amended again in review round 4, [R1](#a-slot-that-cant-be-read-holds-the-role-even-beside-a-valid-one-r1): a slot whose read fails holds the role even beside a valid one.)
- **Content that changed since the save** (an updated game on the card): unknown items are dropped, flags are kept, and if the saved scene no longer exists the role goes back to its start scene.

- **A save counts only once it is verified:** the record is read back, decoded, and compared with the state that was saved. Only then is that slot the newest. Otherwise the next save goes to the same slot again.

## Consequences

- Correctness doesn't depend on rename semantics. It does rely on two assumptions:
  - **A write may tear but is never reordered:** `Storage::write` returns true only once the data has been handed to the medium (fsync on a host, `f_sync`/close on FAT). So save N is on the medium before save N+1 starts overwriting the other slot.
  - **A torn or corrupt slot fails its CRC**, so the other slot still holds the previous save.
- **Residual risk [HW]:** a read-back may be served from a cache rather than the medium, and an SD card's controller may hold acknowledged writes in its own cache. Neither is visible to the game. If the medium loses a write it acknowledged, and the next save then tears, both slots can be lost. Desktop tests model this only as a contract violation; it is checked on hardware.
- Host tests inject torn writes, failed writes, corrupt and truncated reads, and missing slots through a `Storage` wrapper.
- **Residual risk [?]:** a power cut during a FAT metadata update (directory entry, FAT table) can damage more than the file being written, and SD cards don't promise that a sector write is atomic. Two slots don't fully protect against that. For a short game the worst case, losing progress, is acceptable. It is documented here, not engineered away.
- Desktop test results are evidence about the logic, not about SD-card durability. That needs physical validation [HW].
- **FAT facts (ESP-IDF v5.5.5 source, embedded research) [V]:**
  - `f_rename` fails with `FR_EXIST` (`EEXIST`) when the target exists and unlinks nothing, so rename-over-existing is unavailable on the device.
  - Opening with `O_TRUNC` frees the old clusters at once.
  - `fsync` and close write the data, then the directory entry, then wait for the card.

## Amendments (2026-12-10)

The decision stands. This section records how it was confirmed, what the implementation actually does, and what the scheme does and doesn't guarantee.

### What is implemented [V]

- **Paths.** `slotPath()` in `engine/src/save.cpp` builds `<adventure id>/slot0/<role>.sav` and `<adventure id>/slot1/<role>.sav`. `<adventure id>` is the `id` in `adventure.toml`, not the directory name. The paths are relative to the saves `Storage` root:
  - on the device, `/sd/tandem/saves` (`firmware/cardputer/src/main.cpp`; the firmware creates missing directories below `/sd`, never the card root itself);
  - on the desktop, the directory given with `--saves`, or one per simulated player.
- **Naming.** No `<role>.N.sav` scheme was ever implemented. A firmware host test for path joining used `archivist.0.sav` as an arbitrary sample string; it is aligned with the real layout in [#5](https://github.com/skwid138/tandem/issues/5).
- **Why two directories.** In one directory, both slots' directory entries would very likely sit in the same 512-byte directory sector. A torn write of that sector could then damage both entries at once (embedded research, `docs/research/embedded-platform.md`, "Power-loss failure modes").
- **Saving** (`SaveSlots::save`):
  1. Read both slots again: the newest must still hold exactly the record last loaded or saved, and the other an older record, nothing of this role, or the game's own save that didn't verify (review round 4, R2). Otherwise write nothing.
  2. Overwrite the slot that doesn't hold the newest valid record, with the sequence number one higher.
  3. Read that slot back, decode it, and compare the sequence, scene, flags and items with what was saved.
  4. Only then does that slot become the newest.

  A record over the size limit, or a sequence at its maximum, is never written.
- **Resetting** (`SaveSlots::reset`): writes the fresh state twice, once to each slot in turn. The first verified write decides the result: both slots could be read, so their sequences are known, and the fresh state outranks the old progress. The second clears older progress from the other slot; if it fails, that slot keeps a lower-numbered record, and the next save goes there.
- **Restarting over unreadable slots** (`SaveSlots::resetDespiteUnreadable`, the explicit override from the unreadable-saves error): a slot that couldn't be read may hold any sequence, so no sequence is sure to outrank it. The override writes the fresh state to both slots, numbered 1 and 2 as a first start would, then reads both back. It is done only if each slot holds the fresh state or no record at all (a torn write): then nothing old is left to come back. Otherwise it reports failure, the slots stay closed, and the error names the file (review round 4, [R3](#a-restart-over-unreadable-slots-leaves-nothing-old-r3)).
- **`Storage::write` is durable** (`engine/include/tandem/storage.hpp`). On the device, `SdStorage::write` checks `write`, `fsync` and `close`. On the desktop, `HostStorage` fsyncs the file and its directory.

### Filesystem facts this relies on

ESP-IDF v5.5.5 `b774170f`: FatFs R0.15 in `components/fatfs`, Arduino-ESP32 3.3.12 SD driver [V].
- `f_rename` returns `FR_EXIST` (`EEXIST`) when the target exists, and it has its own cross-link window. Rename-over-existing therefore isn't available, and isn't used.
- `open(..., O_TRUNC)` frees the old clusters at once: from then until `fsync`, the slot being written is empty or partial. The other slot is untouched.
- `fsync` writes:
  1. the data;
  2. the directory entry;
  3. the FAT and FSInfo sectors;

  and then waits until the card reports it is no longer busy. Every sector write is checked with CMD13.
- FAT12, FAT16 and FAT32 are supported. exFAT is not supported by this configuration.

### Durability guarantees

These hold under three assumptions:
- **A1.** A write that returned true is on the medium, and writes aren't reordered.
- **A2.** A torn or partial record fails its length, format or CRC check.
- **A3.** The medium neither loses acknowledged data nor returns stale data.

Under A1–A3:
- **G1.** A power cut or failed write during save N+1 never destroys save N, so the next load returns save N.
- **G2.** A save the engine reports as successful has been read back and decoded as exactly that record.
- **G3.** An interrupted save loses at most the progress since the previous verified save. Starting fresh after an interruption requires a violation of A1–A3, or one of the residual risks below.

These are proven only as logic, by host tests: injected torn, failed, short and lying writes, corrupt and truncated reads, and missing slots, plus a targeted mutation check of `save.cpp` (`engine/tests/mutation_check.py`). They aren't proven on an SD card.

### Residual risks (not engineered away)

- **Shared FAT sector [I].** Both slots' cluster chains can sit in the same FAT sector. A torn FAT-sector write can damage both slots, or other files.
- **Card internals [S/?].** SD cards don't promise atomic sector writes, and their controllers may cache acknowledged writes. Since review round 4 (R2), a lost write that shows when the slots are read before the next save makes that save refuse, instead of writing over the last good record; one hidden by a cache still can't be seen.
- **Cached read-back [I].** A read-back may come from a cache rather than the medium, which weakens G2's evidence. That is acceptable, because a lost write is caught at the next load by A2.
- **First save [I].** The first save in an adventure also creates `slot0/` and `slot1/`, which writes directory and FAT sectors once.
- **What's unknown.** How often these happen on real cards is [HW]. The hardware validation plan includes save and load across power cycles. Padding records to a fixed size and overwriting in place is a recorded option (embedded research, "Recommendation"), to be used only if hardware testing shows lost saves.

### Multiple adventures

Saves are keyed by adventure `id` and role. Two adventures that share an `id` would share saves. The adventure library ([#2](https://github.com/skwid138/tandem/issues/2)) must prevent that, which keeps this layout valid for several adventures on one card.

**As implemented ([#2](https://github.com/skwid138/tandem/issues/2)):**
- Every directory whose `id` is shared with another is unplayable, not just all but the first. Copying an adventure can't hand its saves to the copy.
- The check runs on every load in library mode: choosing an adventure, a retry, or a reload. It uses the latest scan.
- Ids must match `[a-z][a-z0-9_]*`, so no adventure can use the firmware diagnostics' `_diag` save folder, or a hidden name.

The slot layout itself is unchanged.

### Unreadable slots fail closed (2026-12-10, [#1](https://github.com/skwid138/tandem/issues/1))

A slot whose read *fails* (an I/O error, as opposed to bytes that don't decode) may still hold the newest progress.
- **With no other valid slot:** the role no longer starts fresh. Starting fresh would overwrite both slots within two saves. Instead the game shows an error naming the file, and waits for a retry. Refreshing the storage first (`Storage::refresh()`, which may remount the card) lets a re-inserted card recover.
- **While the slots are unavailable:** `SaveSlots` loads nothing and refuses `save()` and `reset()`.
- **Explicit override:** the player can choose "Restart this role" (with its confirmation) from that error. It writes the fresh state to both slots and reads them back. It is done only when neither slot holds anything old; otherwise the error says the card itself has a problem and names the file (amended in review round 4, R3).
- **Beside a valid slot** (amended in review round 4, R1): the role is held as well, because the failing slot may hold the newest progress. The same error offers "Play from the last readable save", which, after a confirmation naming the file, plays on from the valid slot and lets the next save replace the one that can't be read.
- **After a failed save,** the next save attempt refreshes the saves storage once first. That covers a card pulled and re-inserted mid-game, without any loop or timer.
- **Proven as logic only:** host tests and a targeted mutation check (`engine/tests/test_recovery.cpp`, `mutation_check.py`). Whether a stale FatFs mount reports a failed read rather than a missing file is [HW].

## Amendments (2026-12-10, review round 4)

An external review of PR #14 (at `b47bff7`) found four ways the slots could act on what the game didn't know about. The two-slot scheme stands; these amendments, in the order they were fixed, change what it refuses and what it asks first. Each is proven as logic only, by host tests, the targeted mutation check (`engine/tests/test_save.cpp`, `test_recovery.cpp`, `test_persistence.cpp`, `mutation_check.py`) and a seeded model test, not on an SD card [HW].

The model test (`engine/tests/test_save_model.cpp`) plays random sequences of saves, failed, torn, lying and unconfirmed writes, read failures, a card pulled and remounted, device restarts, resets, both restarts, "Play from the last readable save", card swaps, another copy of the game saving, and two adventures. After every step it checks that a verified save is never silently replaced by older progress, that a slot that may hold progress the game doesn't know is never written without consent, that a restart reported done leaves nothing to come back, and that progress never crosses identities. CI runs 250 seeds of 60 steps (about 0.2 s; 0.6 s with ASan and UBSan). A deeper search of 30,000 seeds of 150 steps ran clean on 2026-12-10 (`TANDEM_MODEL_RUNS=30000 TANDEM_MODEL_STEPS=150`, about 80 s on the development Mac, unoptimized build). It found one counterexample, now a named test (R2, below). It models the slot logic, not the card.

### A restart over unreadable slots leaves nothing old (R3)

- **Before:** round 3 (T1) made the override succeed once one write verified, at sequence 2^62, so the fresh state would outrank whatever an unread slot held. That held only for the first restart. Afterwards real sequences are at or above 2^62, and a second restart that replaced only one slot wrote 2^62 *below* the old record in the other. Once that slot read again, the discarded progress came back, although the restart had been reported done.
- **Now:** the override writes both slots, reads both back, and reports success only if each holds the fresh state or no record at all. The special sequence is gone. A slot that still can't be read, or still holds a record of the role, means not done: the slots stay closed, and the error names that file. A slot that never reads, even rewritten, therefore can't be restarted over; the error tells the player to check the card on a computer.
- **Both slots are written even if the first write fails:** the player has agreed to lose what they hold, and each slot cleared is one less old record.
- **The ordinary reset is unchanged:** both slots were read, so the first verified write decides.

### A slot that can't be read holds the role, even beside a valid one (R1)

- **Before:** when one slot decoded and the other's read *failed* (an I/O error, not bad bytes), `open()` loaded the valid one and the next save went to the failing slot. Saves alternate, so that slot may have held the newest progress: the player silently went back one save, and the next save destroyed the newer one.
- **Now:** a failing slot beside a valid one is treated like a failing slot alone (`Found::Unavailable`): nothing loads, nothing is saved, and the error names the file; Enter retries (refresh, then reopen).
- **The way out:** that error's menu adds "Play from the last readable save", only when the other slot holds a valid record. Its confirmation names the file that can't be read and says it will be replaced and whatever it holds lost. Confirmed, the card is refreshed, the slots are opened again with the player's consent, and the valid record loads; the next save goes to the failing slot, as it always would. Without this, the only way out would be Restart, which discards everything.
- **The consent covers exactly what the confirmation named** (amended in review round 5, P1): the slot that couldn't be read and the bytes of the readable record (`SaveSlots::Consent`). If by the time it is confirmed another slot fails, both fail, or the readable record is a different one (a flaky card, another card), nothing loads or is replaced, and the saves error shows again with what is wrong now. If neither slot fails any more, the slots open as usual and the newest record loads. Before this, the agreement went to whichever slot failed at the later open, and a flaky card could lose its newer slot.
- **Once given, it covers the named slot whatever that slot later holds or reads as** (round 5, U4), until a save replaces it. A slot that reads again, still holding its old record, used to make every later save a "change". A different card is still caught, because the newest record must match byte for byte.
- **Unchanged:** a torn, corrupt or oversized file, or a record of another adventure or role, holds nothing to keep, so it is still ignored and overwritten. Restart this role stays on the menu.

### Nothing is written over slots that changed (R2)

- **Before:** after a failed write the game refreshes the storage, but `SaveSlots` kept the slot and sequence it had learned before. With a different card holding the same adventure and role, a desktop save folder replaced by a restored backup, or a second copy of the game saving to the same folder, the next save could overwrite that card's newest record, or land below its higher sequence and be lost at the next load. Either the player's progress or the other card's was destroyed. The desktop needed no refresh for this: `HostStorage` reads fresh every time.
- **Now:** `SaveSlots` remembers the bytes of the record it last loaded or verified, and a CRC-32 of each record it has written to storage since the slots were opened or a save verified (the last eight). (Amended in review round 5, P2: at first only the last unverified write was remembered, so a write that never reached the card made an earlier one that had landed look like someone else's.) Before every write (a save, or each write of a reset) it reads both slots again; this is no refresh, and the game's one-refresh-per-attempt policy is unchanged. It writes only if:
  - the newest slot still holds exactly the remembered record (that is what tells this card from another), or, when no record is known, neither slot holds one of this role;
  - the other slot holds no record of this role that isn't older, except one of the game's own writes since the slots were opened or a save verified (a write that failed may still have landed). Only writes actually issued to storage count. Beyond the last eight the oldest are forgotten, which can only refuse a save, never allow one;
  - no slot's read fails. The slot the player agreed to replace (R1) isn't checked at all, until a save replaces it (round 5, U4). That the game read a slot when it opened them, or wrote it since, is no proof: another copy of the game may have saved there in the meantime. (The first version accepted those; the model test found the counterexample, below.) A slot that stays unreadable couldn't verify a save anyway.
- **Otherwise nothing is written,** and the save fails with `Failure::Changed` (or `Storage`, when a read failed). The footer says the save failed; leaving the role asks first, saying "its save files have changed since this role loaded them". The ways out are the existing ones: leave without it, then choose the role again, which loads what the slots now hold; Restart this role; or switching the device off and on.
- **Cost:** two extra small reads per save, and saves come one per state change.
- **A reload that keeps the progress in memory never reopens the slots** (since R4, below), so it can't take its bearings from a changed card and then write the progress in memory over it.
- **Found by the model test** (`engine/tests/test_save_model.cpp`, seed 15): another copy of the game saved a newer record into the other slot; this game refused to save over it (`Changed`), then that slot stopped reading, and the next save wrote over it because the slot had read fine at open. Regression test: "a newer save from another copy of the game, then unreadable, is never written over".
- **Residual [I]:** a card holding a byte-identical copy of the remembered record (a cloned card) passes the check. Two copies of the game saving the same role to one folder are refused, not merged. A slot the player agreed to replace is written while it can't be read, whatever another copy may have saved there since.

### Progress never moves to another adventure id (R4)

- **Before:** when a reload (Enter on an error screen, or F5 in the simulator) found that the adventure's `id` had changed, it opened the new id's slots but kept the progress in memory, so the next save wrote the old id's progress into the new id's saves, over any record already there. A role id change was already isolated: the role is gone, so the player chooses again or sees an error.
- **Decision (the owner's): strong isolation.** Progress belongs to one (adventure id, role id) and is never migrated automatically. Ordinary edits under the same ids keep it, as before.
- **Now:** a reload that finds the slots aren't open for the adventure's id starts the role as if it had just been chosen, from the new id's own saves or fresh; the progress stays on the card under the old id. Progress that couldn't be saved is dropped, and the player is told ("Progress that couldn't be saved was dropped: this adventure's id has changed, …"). No save is attempted under the old id first: a retry never writes, and saves were already failing.
- **Consequences:** the progress held in memory always belongs to the slots that are open, so a reload that keeps it never reopens them (see R2), and nothing can be saved across ids. There is no migration feature.


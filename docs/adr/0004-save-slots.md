# ADR-0004: Saves use two alternating slots with a checksum, not rename

- Status: Accepted (2026-12-10, after the review rounds). Physical durability on an SD card is still [HW].
- Date: 2026-12-10
- History: Proposed earlier on 2026-12-10, "to be confirmed by the SD-card filesystem research (`docs/research/`), and never by desktop tests alone". The research confirmed the FAT behavior from source and amended the layout; see [Amendments](#amendments-2026-12-10). Review round 4 amended how the slots treat what the game doesn't know about; see [Amendments, review round 4](#amendments-2026-12-10-review-round-4). Review round 5 (2026-12-11) bound the player's consent to what it named, made every confirmed restart one operation that writes the readable save last, and added liveness checks to the model test; see [Amendments, review round 5](#amendments-2026-12-11-review-round-5). On 2026-12-13 the owner decided that files a newer version may have written are kept, not treated as holding nothing; see [Amendment (2026-12-13)](#amendment-2026-12-13-files-a-newer-version-may-have-written-are-kept).

## Context

Each device saves one role's progress on the SD card. Power can be lost at any moment: a flat battery, the power switch, the card pulled out. A save must never leave the player with nothing when a previous good save existed.

The usual desktop pattern, writing a temporary file and renaming it over the old one, relies on rename atomically replacing an existing file (POSIX). FAT on the ESP32 goes through FatFs. FatFs's `f_rename` is believed to fail when the destination exists [S/I, to verify against the ESP-IDF VFS and FatFs sources]. If so, the pattern becomes "delete, then rename", and that leaves a window with no save at all.

## Decision

- Each role has two slot files, `<adventure>/slot0/<role>.sav` and `<adventure>/slot1/<role>.sav`, relative to the saves `Storage` root. The platform chooses that root: `/tandem/saves` on the SD card, and one directory per simulated player on the desktop. The slots sit in separate directories, so their directory entries never share a directory sector. A torn write of that sector, while a file is closed, then can't damage both slots at once [I; ESP-IDF v5.5.5 FatFs source, embedded research]. (Corrected 2026-12-10: this sentence first said "FAT sector". The two files can still share a sector of the FAT itself; see the residual risks.)
- A save record is text: a format line, a sequence number, the adventure and role, the scene, the flags and the items, then a CRC-32 over everything before it.
- **Saving** overwrites the slot that does *not* hold the newest valid record, with the sequence number one higher. (Amended in review round 4, [R2](#nothing-is-written-over-slots-that-changed-r2): first it reads both slots again, and writes nothing unless they still hold what the game loaded or last saved.)
- **Loading** reads both slots, keeps those that parse, have a matching CRC, a known format and the right adventure and role, and uses the one with the higher sequence. If neither is valid, the role starts fresh, and the screen says so if a save file existed. (Amended 2026-12-10, #1: if a slot's read *fails* and no slot is valid, the role doesn't start fresh; see [Unreadable slots fail closed](#unreadable-slots-fail-closed-2026-12-10-1). Amended again in review round 4, [R1](#a-slot-that-cant-be-read-holds-the-role-even-beside-a-valid-one-r1): a slot whose read fails holds the role even beside a valid one. Amended 2026-12-13: so does a record of a later format, or a file over the size limit; see [below](#amendment-2026-12-13-files-a-newer-version-may-have-written-are-kept).)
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
  1. Read both slots again: the newest must still hold exactly the record last loaded or saved, and the other an older record, nothing of this role, or the game's own save that didn't verify (review round 4, R2; since round 5, any of its writes since the slots were opened or a save verified, in the slot about to be written). Otherwise write nothing.
  2. Overwrite the slot that doesn't hold the newest valid record, with the sequence number one higher.
  3. Read that slot back, decode it, and compare the sequence, scene, flags and items with what was saved.
  4. Only then does that slot become the newest.

  A record over the size limit, or a sequence at its maximum, is never written.
- **Resetting** (`SaveSlots::reset`): writes the fresh state twice, once to each slot in turn. The first verified write decides the result. The second clears older progress from the other slot; if it fails, that slot keeps a lower-numbered record, and the next save goes there. `SaveSlots::resetDespiteUnreadable` is the explicit override from the unreadable-saves error: it writes both slots, and both writes must verify. (Superseded 2026-12-10, review round 4, [R3](#a-restart-over-unreadable-slots-leaves-nothing-old-r3): the override then needed each slot to hold the fresh state or no record, and at least one to hold the fresh state. Superseded again 2026-12-11, review round 5: both are one `SaveSlots::restart`, next.)
- **Restarting** (`SaveSlots::restart`, review round 5, [P3](#every-confirmed-restart-writes-over-what-the-slots-hold-p3-p5)): every confirmed "Restart this role", from a scene or from an error, is the player's consent to lose this role's progress on this card, whatever the slots hold. It reads both slots afresh. The newest record that can be read is written last, numbered two above itself; the other slot first gets the fresh state numbered one above it. Once that slot reads back as written, the newest is overwritten too, and the restart is done even if that last write fails: the fresh state outranks everything left, as after an ordinary save. With nothing readable, the slot that couldn't be read goes first, both are written (numbered 1 and 2), and the restart is done only if each holds the fresh state, or no record after a write that said it landed, and at least one holds the fresh state. On failure it stops at the first slot it couldn't clear, names it, and the screen says what is left.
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
- **While the slots are unavailable:** `SaveSlots` refuses `save()` and `reset()`. (Since review round 4 it also loads nothing; since round 5 there is no `reset()`, and only a confirmed restart writes.)
- **Explicit override:** the player can choose "Restart this role" (with its confirmation) from that error. It writes the fresh state to both slots, and both writes must verify, or the error says the card itself has a problem. (Superseded 2026-12-10, review round 4, R3: done only when neither slot holds anything old. Superseded again 2026-12-11, review round 5, U1 and P4: the readable newest is written last, and a slot that shows no record counts only if its write said it landed; see [Restarting](#what-is-implemented-v).)
- **Beside a valid slot,** a failing slot is ignored as before. At most the one save it may hold is at risk, and refusing would lock the player out over one bad file. (Superseded 2026-12-10, review round 4, [R1](#a-slot-that-cant-be-read-holds-the-role-even-beside-a-valid-one-r1): the role is held as well, and the error offers to play on from the valid slot.)
- **After a failed save,** the next save attempt refreshes the saves storage once first. That covers a card pulled and re-inserted mid-game, without any loop or timer.
- **Proven as logic only:** host tests and a targeted mutation check (`engine/tests/test_recovery.cpp`, `mutation_check.py`). Whether a stale FatFs mount reports a failed read rather than a missing file is [HW].

## Amendments (2026-12-10, review round 4)

An external review of PR #14 (at `b47bff7`) found four ways the slots could act on what the game didn't know about. The two-slot scheme stands; these amendments, in the order they were fixed, change what it refuses and what it asks first. Each is proven as logic only, by host tests, the targeted mutation check (`engine/tests/test_save.cpp`, `test_recovery.cpp`, `test_persistence.cpp`, `mutation_check.py`) and a seeded model test, not on an SD card [HW].

The model test (`engine/tests/test_save_model.cpp`) plays random sequences of saves, failed, torn, lying and unconfirmed writes, read failures, a card pulled and remounted, device restarts, resets, both restarts, "Play from the last readable save", card swaps, another copy of the game saving, and two adventures. After every step it checks that a verified save is never silently replaced by older progress, that a slot that may hold progress the game doesn't know is never written without consent, that a restart reported done leaves nothing to come back, and that progress never crosses identities. CI runs 250 seeds of 60 steps (about 0.2 s; 0.6 s with ASan and UBSan). It found one counterexample, now a named test (R2, below); after that fix, a deeper search of 30,000 seeds of 150 steps ran clean on 2026-12-10 (`TANDEM_MODEL_RUNS=30000 TANDEM_MODEL_STEPS=150`, about 80 s on the development Mac, unoptimized build). It models the slot logic, not the card, and in round 4 it checked safety only: a `save()` that never wrote passed it. Round 5 added two liveness checks; see [below](#found-by-the-model-test).

### A restart over unreadable slots leaves nothing old (R3)

- **Before:** round 3 (T1) made the override succeed once one write verified, at sequence 2^62, so the fresh state would outrank whatever an unread slot held. That held only for the first restart. Afterwards real sequences are at or above 2^62, and a second restart that replaced only one slot wrote 2^62 *below* the old record in the other. Once that slot read again, the discarded progress came back, although the restart had been reported done.
- **Now:** the override writes both slots, reads both back, and reports success only if each holds the fresh state or no record at all, and at least one holds the fresh state (this condition was in the code but missing here; added in round 5, U8). The special sequence is gone. A slot that still can't be read, or still holds a record of the role, means not done: the slots stay closed, and the error names that file. A slot that never reads, even rewritten, therefore can't be restarted over; the error tells the player to check the card on a computer.
- **Both slots are written even if the first write fails:** the player has agreed to lose what they hold, and each slot cleared is one less old record.
- **The ordinary reset is unchanged:** both slots were read, so the first verified write decides.
- (Superseded 2026-12-11, review round 5: both are one restart, which writes the readable newest last; see [Restarting](#what-is-implemented-v).)

### A slot that can't be read holds the role, even beside a valid one (R1)

- **Before:** when one slot decoded and the other's read *failed* (an I/O error, not bad bytes), `open()` loaded the valid one and the next save went to the failing slot. Saves alternate, so that slot may have held the newest progress: the player silently went back one save, and the next save destroyed the newer one.
- **Now:** a failing slot beside a valid one is treated like a failing slot alone (`Found::Unavailable`): nothing loads, nothing is saved, and the error names the file; Enter retries (refresh, then reopen).
- **The way out:** that error's menu adds "Play from the last readable save" (renamed in round 5, U10: "Use the save that can still be read", since "last" read as "latest" and the save may be the older one), only when the other slot holds a valid record. Its confirmation names the file that can't be read and says it will be replaced and whatever it holds lost. Confirmed, the card is refreshed, the slots are opened again with the player's consent, and the valid record loads; the next save goes to the failing slot, as it always would. Without this, the only way out would be Restart, which discards everything.
- **The consent covers exactly what the confirmation named** (amended in review round 5, P1): the slot that couldn't be read and the bytes of the readable record (`SaveSlots::Consent`). If by the time it is confirmed another slot fails, both fail, or the readable record is a different one (a flaky card, another card), nothing loads or is replaced, and the saves error shows again with what is wrong now. If neither slot fails any more, the slots open as usual and the newest record loads. Before this, the agreement went to whichever slot failed at the later open, and a flaky card could lose its newer slot.
- **When the save that can be read is the role's starting point** (its start scene, no flags or items), such as the fresh start a restart that failed part-way left behind, the confirmation says so ("That save is the role's starting point."; round 5 re-check, N1). The saves error's "Your saved progress is left untouched until it can be" is left as it is: it says what the game will do from then on, which stays true, the screen after the failed restart already said what it left, and after a power cycle the game can't tell a restart touched the file.
- **Once given, it covers the named slot whatever that slot later holds or reads as** (round 5, U4), until a save replaces it. A slot that reads again, still holding its old record, used to make every later save a "change". A different card is still caught, because the newest record must match byte for byte.
- **Unchanged:** a torn, corrupt or oversized file, or a record of another adventure or role, holds nothing to keep, so it is still ignored and overwritten. Restart this role stays on the menu. (Amended 2026-12-13: an oversized file, and a record of a later save format, are now kept; see [below](#amendment-2026-12-13-files-a-newer-version-may-have-written-are-kept).)

### Nothing is written over slots that changed (R2)

(Narrowed in the pre-hardware closeout, [N4](#what-the-change-check-is-and-isnt-n4): this is a check made just before each write, not a lock.)

- **Before:** after a failed write the game refreshes the storage, but `SaveSlots` kept the slot and sequence it had learned before. With a different card holding the same adventure and role, a desktop save folder replaced by a restored backup, or a second copy of the game saving to the same folder, the next save could overwrite that card's newest record, or land below its higher sequence and be lost at the next load. Either the player's progress or the other card's was destroyed. The desktop needed no refresh for this: `HostStorage` reads fresh every time.
- **Now:** `SaveSlots` remembers the bytes of the record it last loaded or verified, and a CRC-32 of each record it has written to storage since the slots were opened or a save verified (the last eight distinct records). (Amended in review round 5, P2: at first only the last unverified write was remembered, so a write that never reached the card made an earlier one that had landed look like someone else's.) Before every write (a save, or each write of a reset) it reads both slots again (superseded 2026-12-11, review round 5, P3: `reset()` is gone, and the confirmed restart that replaced it deliberately skips this check, since the player has agreed to lose what the slots hold; only `save()` makes it now); this is no refresh, and the game's one-refresh-per-attempt policy is unchanged. It writes only if:
  - the newest slot still holds exactly the remembered record (that is what tells this card from another), or, when no record is known, neither slot holds one of this role;
  - the other slot holds no record of this role that isn't older, except one of the game's own writes since the slots were opened or a save verified (a write that failed may still have landed). Only writes actually issued to storage count. Each distinct record is remembered once, so retries of the same save don't push out an earlier write that landed (round 5 re-check, Q1); beyond eight distinct records the oldest are forgotten, which can only refuse a save, never allow one;
  - no slot's read fails. The slot the player agreed to replace (R1) isn't checked at all, until a save replaces it (round 5, U4). That the game read a slot when it opened them, or wrote it since, is no proof: another copy of the game may have saved there in the meantime. (The first version accepted those; the model test found the counterexample, below.) A slot that stays unreadable couldn't verify a save anyway.
- **Otherwise nothing is written,** and the save fails with `Failure::Changed` (or `Storage`, when a read failed). The footer says the save failed; leaving the role asks first, saying "its save files have changed since this role loaded them" (since round 5, U10: "this role's save files are no longer the ones this game loaded or saved"). The ways out are the existing ones: leave without it, then choose the role again, which loads what the slots now hold; Restart this role; or switching the device off and on. (Restart was itself refused as a change until review round 5, P3, which left a fixed-role build only the power switch.)
- **Cost:** two extra small reads per save, and saves come one per state change.
- **A reload that keeps the progress in memory never reopens the slots** (since R4, below), so it can't take its bearings from a changed card and then write the progress in memory over it.
- **Found by the model test** (`engine/tests/test_save_model.cpp`, seed 15): another copy of the game saved a newer record into the other slot; this game refused to save over it (`Changed`), then that slot stopped reading, and the next save wrote over it because the slot had read fine at open. Regression test: "a newer save from another copy of the game, then unreadable, is never written over".
- **Residual [I]:** a card holding a byte-identical copy of the remembered record (a cloned card) passes the check. The consent to replace an unreadable slot (R1) is bound to bytes in the same way, so it holds on a clone too: a cloned card whose same slot fails, beside the same readable record, has that slot replaced. Two copies of the game saving the same role to one folder are refused, not merged. A slot the player agreed to replace is written whatever it holds or reads as by then (round 5, U4), whatever another copy may have saved there since.

### Progress never moves to another adventure id (R4)

- **Before:** when a reload (Enter on an error screen, or F5 in the simulator) found that the adventure's `id` had changed, it opened the new id's slots but kept the progress in memory, so the next save wrote the old id's progress into the new id's saves, over any record already there. A role id change was already isolated: the role is gone, so the player chooses again or sees an error. (Amended in review round 5, U3: but what that role held in memory was dropped without a word, and a stale "Saving failed!" stayed for the next role.)
- **Decision (the owner's): strong isolation.** Progress belongs to one (adventure id, role id) and is never migrated automatically. Ordinary edits under the same ids keep it, as before.
- **Now:** a reload that finds the slots aren't open for the adventure's id starts the role as if it had just been chosen, from the new id's own saves or fresh; the progress stays on the card under the old id. Progress that couldn't be saved is dropped, and the player is told ("Progress that couldn't be saved was dropped: this adventure's id has changed."; since round 5, U9, followed by where play goes on, only where that is true). No save is attempted under the old id first: a retry never writes, and saves were already failing.
- **Consequences:** the progress held in memory always belongs to the slots that are open, so a reload that keeps it never reopens them (see R2), and nothing can be saved across ids. There is no migration feature.

## Amendments (2026-12-11, review round 5)

Two more independent reviews of the round-4 fixes (at `7401645`), one on persistence and one on the player's view, each with reproducing probes. The two-slot scheme stands.

### Consent as named, and the game's own writes (P1, U4, P2)

- **"Use the save that can still be read"** now carries a `Consent`: the slot that couldn't be read and the bytes of the readable record. It is applied only if the slots are still exactly so; once applied, it covers the named slot whatever it later reads as, until a save replaces it. See the R1 amendment above.
- **The game's own writes** are remembered as a CRC-32 of each record written since the slots were opened or a save verified (the last eight distinct records), not just the last one, and are accepted only in the slot a save is about to replace. See the R2 amendment above.

### Every confirmed restart writes over what the slots hold (P3, P5)

- **Before:** an in-game Restart was an ordinary reset, refused like a save when the slots had changed or a read had failed. The way out of `Changed` that R2 promised didn't exist, and a fixed-role build without the library had only the power switch. A Restart whose first write landed but reported failure said "Your progress is as it was", yet the next start loaded the fresh state.
- **Now:** every confirmed Restart, from a scene or from an error, is consent to lose this role's progress on this card, whatever the slots hold, and goes through one `SaveSlots::restart` (see [Restarting](#what-is-implemented-v)). A slot that reads back as the very record written counts, even if its write reported failure: the player has already agreed to lose what it held, and the worst a lost write can do is the fresh start the player asked for.
- **The ordinary case stays truthful:** with both slots readable, the restart writes the older slot first and the newest last, numbered above it, which is what the old reset did.

### The readable newest record is written last (U1)

- **Before:** a restart over unreadable saves wrote the fresh state over the readable slot first, then failed on the unreadable one, and said the role couldn't start over; "Play from the last readable save" then played the fresh state.
- **Now:** the newest record that can be read is written last. A restart that fails leaves it untouched, still offered, and the screen says so ("The save that can still be read is unchanged"). If the failing slot couldn't even be read back, it says that too, rather than claiming nothing changed. With nothing readable, a restart that fills one slot before failing on the other says the other file now holds the fresh start.

### Cleared means the write said it landed (P4, U8)

- A slot that reads back with no record counts as cleared only if its write returned true: a read can be wrong, and the old record may still be there. Beside a readable newest record, only the fresh state itself will do before that record is touched. A restart is done only if at least one slot holds the fresh state.

### What a reload drops, it says truthfully (U3, U9)

- **A role id change** (the role chosen on the title screen is gone) now drops what that role held in memory like an adventure id change: the failed-save flag is cleared, and if anything couldn't be saved, a message says so before the role selection ("Progress that couldn't be saved was dropped: its role is no longer in this adventure.").
- **The adventure id change's notice** said the role went on "from the saves kept under the new id", even when there were none, or when the role then stopped on an error. It now says "The role goes on from the save kept under the new id." only after a save loaded, "There are no saves under the new id, so the role starts from the beginning." when there were none, joins the unreadable save's own notice, and on an error says only what was dropped.

### Found by the model test

Round 5 reworked the model: the consent to play on from a readable save is checked against the slot and record its confirmation named, with the card sometimes changing between the two; every confirmed restart is consent to lose what the slots hold; a refused write no longer makes a damaged file readable; a pending read failure belongs to one card; and the "own write" exemption lasts only until the slots are opened or a save verifies, as in `SaveSlots`. It also gained two liveness checks:

- **L1:** with the slots open, every read clean, nothing but this game's own saves having written them since they were opened or a save verified (no other writer, no card swap, no restart that failed part-way), and fewer than eight writes since, a save whose writes all land succeeds, whatever earlier saves did.
- **L2:** a restart reported done leaves the fresh state as what loads next.

With the fixes below, 30,000 seeds of 150 steps ran clean on 2026-12-11 (about 90 s). The model now fails on a `save()` that never writes, and on the bookkeeping mutants C8-C10 that it used to miss.

- **Seed 127:** with no record known, a restart wrote slot 0 (sequence 1), and its write to slot 1 (sequence 2) landed but couldn't be read back. The next save went to slot 0, numbered 1, and verified, while slot 1's fresh start outranked it. The game's own unverified writes are now accepted only in the slot a save is about to replace. Regression test: "a fresh start a failed restart left in the other slot is never left to outrank a later save".
- **Seed 1347 (L1):** two restarts that each failed part-way left a fresh state numbered 1 in each slot. `open()` loads slot 0 on a tie, but every save was then refused, because slot 1's record wasn't older. A record in the other slot now counts as behind the newest when `open()` would rank it so: an older sequence, or the same one in slot 1 when the newest is in slot 0. Regression test: "equal sequences in both slots don't block saving".


## Amendments (2026-12-11, pre-hardware closeout)

### What the change check is, and isn't (N4)

The check before every save (R2) is a consistency check, not a lock or an atomic protocol. It narrows "Nothing is written over slots that changed" above to what it can deliver.

- **The operating model:**
  - one active writer per adventure and role save namespace (`saves/<adventure id>/…/<role id>.sav`);
  - independently simulated players use independent save roots (`--saves`).
- **What the check does:** it detects changes that are visible when the slots are read just before a write, conservatively, and then refuses to write.
- **What it doesn't promise:**
  - protection from a second writer saving between that read and the write;
  - protection from a card replaced or a folder restored during a save;
  - safety against FAT metadata damage (see "Shared FAT sector" above);
  - safety against an SD controller's write cache (see "Card internals").
- **No locking is planned.** The operating model makes a second writer a misuse, not a case to coordinate.

### Recovery acts only on the adventure it was confirmed for (N1)

- **Before:** "Use the save that can still be read" and Restart this role, confirmed on a saves error, remounted only the saves. They went on with the `adventure.toml` loaded when the error was shown. If, in between, the card's adventure changed id, a second folder took the id, or the role left, the old id's saves were played from or written over. A role chosen on the title screen likewise opened the saves of the id loaded earlier.
- **Now, recovery:** both confirmations remount the card and load the adventure again first. They act only if the id and the role are still those the confirmation was shown for, and no other folder shares the id. Otherwise nothing is written, and the error says "The adventure changed on the card, so nothing was done." Enter then loads the adventure as it is now, like any retry.
- **Now, the title screen:** a role chosen there loads the adventure again and finds the role by its id.
- **Unchanged:** Restart in play writes to the slots of the progress in memory, never another id's. Unlike an ordinary save, it skips the change check (it is consent to discard). So after a failed save, a card swapped for one with the same adventure id and role has that role's slots written over by a confirmed Restart. That is the same residual as the next bullet.
- **Residual [I]:** the engine can't tell one physical card from another. A card swapped for one with the same adventure id and role is acted on as the same card, within the consent's byte binding (R1, P1).

### A restart that wasn't done says saving failed (N2)

A restart in play that wasn't done now sets the failed-save state, so the footer says saving failed and leaving asks first. The exception is when the record kept is the one this game last saved or loaded, untouched, and nothing can load in its place: then the screen's "Your progress is as it was" is true, and nothing more is said.

- **Found by the closeout review (P-A):** "kept" first meant "the newest record the restart could read". A read that failed during the restart made it keep an older record while it tore the newer one, and the screen said the progress was as it was. `Restarted::keptLatest` now compares the kept record with the one remembered, and a mismatch counts as unknown.
- **Conservative [I]:** a restart refused by a card that writes nothing, before a role has saved twice, reads its empty slot back as Missing and reports saving failed, though nothing changed. Accepted: a false alarm is safer than a silent loss. The Problem cue follows it.

## Amendment (2026-12-12, after the merge)

### A confirmed restart on a card whose saves changed: accepted for the first release (C2)

- **The behaviour, unchanged:** a confirmed Restart this role writes over the current adventure and role's slots on the card that is in the device, whatever they hold, including saves the change check found were not the ones this game loaded or last saved. That is what makes it the way out of saves that changed ([Every confirmed restart writes over what the slots hold](#every-confirmed-restart-writes-over-what-the-slots-hold-p3-p5)).
- **The owner's decision (2026-12-12):** accepted as it is for the first release, whose sessions never swap cards while the device is powered. No persistence change, and still no lock or atomic protection against a second writer ([N4](#what-the-change-check-is-and-isnt-n4)).
- **Tracked:** a clearer, stronger confirmation when the saves changed, as an early post-release improvement ([#15](https://github.com/skwid138/tandem/issues/15)).

## Amendment (2026-12-13): files a newer version may have written are kept

### The hazard

- **Before:** an engine that couldn't decode a slot treated it as holding nothing. A newer version of the game saves to the slot that doesn't hold its newest record, so after an update the other slot often still holds this engine's older record. With both on the card, this engine:
  1. played on from the older record (a silent step back);
  2. then its next save went to the other slot, and wrote over the newer progress.

  The same went for a file over `kMaxSaveRecordBytes`, which this engine never reads (verified in `save.cpp` at `911f512`; reproduced by `engine/tests/test_save_protection.cpp` against it).
- **The owner's decision (2026-12-13):** protect such files.
  - Keep the two slots, the record format and its version (`tandem-save 1`), `kMaxSaveRecordBytes`, the paths and every rule above.
  - No versioned save paths. They were considered on 2026-12-13 and withdrawn: they bring silent rollback after a downgrade, and forks after an upgrade.

### What is kept

`SaveSlots::open` reads each slot as before, with the same 4,096-byte limit. A slot is **kept** when it holds:

- **a record of a later format:** the first line is `tandem-save N`, N a decimal number without a leading zero, N ≠ 1, of any length (no number is parsed), ending in `\n` (`isLaterSaveFormat`). This engine can't check the rest of such a record (its CRC, adventure or role), so it doesn't try;
- **a file over 4,096 bytes.** `Storage::read` reports it as too large before reading anything, so it costs no RAM. This engine never writes one, but a later version might.

Still **holding nothing**, as before:

- torn or corrupt records of this format. G1 relies on that: the other slot holds the previous save;
- files torn within their first line (no version's record lacks a whole first line);
- first lines no version writes: a leading zero, a sign, extra spaces, `\r`, anything but digits;
- files without the `tandem-save ` start;
- this format's records of another adventure or role.

### What the game does

- **At open,** a kept slot makes the role `Unavailable`, even beside a valid record. Nothing loads. `SaveSlots::problem()` says why (`LaterFormat` or `TooLarge`), and `unreadablePath()` names the slot. A kept file is named before a slot whose read failed: it is what a restart would destroy, and what a newer version would read (review B1-1).
- **The error** says what would help:
  - a later format: "Save file … is from a newer version of the game, which may be needed to play on from it. Your saved progress is left untouched.";
  - an oversized file: "… is too large for this version of the game. It may be from a newer version, …".

  Enter retries, as for any saves error.
- **No "Use the save that can still be read"** is offered beside a kept file. That entry is consent to replace one file in exchange for an older record. For a file a newer version wrote, it would be a deliberate step back that the narrow consent mechanism wasn't made to inform, so it is left out.
- **From that error, only a confirmed Restart this role replaces a kept file.** Its confirmation adds: "That includes the save file this version of the game can't read, which may hold newer progress."
  - **Current evidence.** The restart remounts the card and reads the slots again before writing. If they now hold a kept file and the confirmation didn't warn of one (the remount made it readable only then, or the card changed), nothing is written. The saves error shows what is there, with "Nothing was done: the restart's confirmation didn't say it would replace this file." The next confirmation warns (review B1-2).
  - **Done means gone.** A restart counts a slot as cleared only if it no longer holds a kept file: a later format's record isn't a record to this format's decoder, but a write that didn't land leaves it there (review B1-3).
  - **Afterwards,** `problem()` no longer describes the slots, done or not; only a fresh open says what is there (reviews B1-4, B2-3).
- **Unchanged:** a Restart in play writes over whatever the slots hold, with its usual confirmation, as do the simulator's reset key (`Game::resetProgress`) and a save into a slot whose read failed after the player agreed to replace it (U4).
- **The check before every save** refuses (`Failure::Changed`) a kept file in either slot, other than one the player agreed to replace: a newer game on the same card, or the card swapped, since the slots were opened. An oversized file was overwritable before (round 5, P6).

### Consent and current evidence

- **The consent to replace a slot whose read failed** (R1, P1) still names that slot and the bytes of the readable record. It applies only if, at the consented open, the slots are still as named and no slot is kept. So if the unreadable slot now reads and holds a later format's record, or the named readable record has become one, nothing loads and nothing is written.
- **Once applied,** the consent covers the named slot whatever it later reads as, until a save replaces it (U4, unchanged), including a later version's file. Its confirmation said the file "will be replaced, and any progress it holds will be lost", without anyone knowing what it held.

### The rule for later formats

- Every later save format must begin with the line `tandem-save N`, N > 1, written as above, so that engines from this one on keep its records.
- A later version that raises the record size is protected too: older engines keep its files as too large.
- A later version must not rely on an engine from before this amendment keeping anything.

### Limits of the protection

- **Only engines from this amendment on protect.** Builds before it treat these files as holding nothing, and a later version can't change that. No build has been released to players yet, so only development builds are affected.
- **Fail closed:**
  - A corruption that turns this format's version digit into another digit (`tandem-save 1` → `tandem-save 3`) makes a record look like a later one: the role is held, instead of falling back to the other slot.
  - A later version's torn record whose first line survived is kept, though that version would ignore it.
  - A later format's record of another adventure or role, copied into this path, is kept.
  - A FAT directory entry whose size field is damaged to more than 4,096 bytes makes the slot read as too large: the role is held, where before the other slot loaded [I] (review B1-5).

  The way out of each: the newer version, or Restart this role.
- **Unchanged:** a Restart in play writes over whatever the slots hold, including a later version's file put on the card mid-game, with the plain confirmation (2026-12-12, C2; [#15](https://github.com/skwid138/tandem/issues/15)).
- **Proven as logic only:**
  - host tests (`engine/tests/test_save_protection.cpp`, and the cases in `test_save.cpp` and `test_persistence.cpp` that this amendment reversed);
  - the model test's invariant I5 (a newer version saves on either card; its files are never written over without consent, and nothing loads beside them);
  - the targeted mutation check.

  Not on an SD card [HW].

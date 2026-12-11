# ADR-0004: Saves use two alternating slots with a checksum, not rename

- Status: Accepted (2026-12-10, after the review rounds). Physical durability on an SD card is still [HW].
- Date: 2026-12-10
- History: Proposed earlier on 2026-12-10, "to be confirmed by the SD-card filesystem research (`docs/research/`), and never by desktop tests alone". The research confirmed the FAT behavior from source and amended the layout; see [Amendments](#amendments-2026-12-10).

## Context

Each device saves one role's progress on the SD card. Power can be lost at any moment: a flat battery, the power switch, the card pulled out. A save must never leave the player with nothing when a previous good save existed.

The usual desktop pattern, writing a temporary file and renaming it over the old one, relies on rename atomically replacing an existing file (POSIX). FAT on the ESP32 goes through FatFs. FatFs's `f_rename` is believed to fail when the destination exists [S/I, to verify against the ESP-IDF VFS and FatFs sources]. If so, the pattern becomes "delete, then rename", and that leaves a window with no save at all.

## Decision

- Each role has two slot files, `<adventure>/slot0/<role>.sav` and `<adventure>/slot1/<role>.sav`, relative to the saves `Storage` root. The platform chooses that root: `/tandem/saves` on the SD card, and one directory per simulated player on the desktop. The slots sit in separate directories, so their directory entries never share a directory sector. A torn write of that sector, while a file is closed, then can't damage both slots at once [I; ESP-IDF v5.5.5 FatFs source, embedded research]. (Corrected 2026-12-10: this sentence first said "FAT sector". The two files can still share a sector of the FAT itself; see the residual risks.)
- A save record is text: a format line, a sequence number, the adventure and role, the scene, the flags and the items, then a CRC-32 over everything before it.
- **Saving** overwrites the slot that does *not* hold the newest valid record, with the sequence number one higher.
- **Loading** reads both slots, keeps those that parse, have a matching CRC, a known format and the right adventure and role, and uses the one with the higher sequence. If neither is valid, the role starts fresh, and the screen says so if a save file existed. (Amended 2026-12-10, #1: if a slot's read *fails* and no slot is valid, the role doesn't start fresh; see [Unreadable slots fail closed](#unreadable-slots-fail-closed-2026-12-10-1).)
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
  1. Overwrite the slot that doesn't hold the newest valid record, with the sequence number one higher.
  2. Read that slot back, decode it, and compare the sequence, scene, flags and items with what was saved.
  3. Only then does that slot become the newest.

  A record over the size limit, or a sequence at its maximum, is never written.
- **Resetting** (`SaveSlots::reset`): writes the fresh state twice, once to each slot in turn. The first verified write decides the result. The second clears older progress from the other slot; if it fails, that slot keeps a lower-numbered record, and the next save goes there. `SaveSlots::resetDespiteUnreadable` is the explicit override from the unreadable-saves error: it writes both slots, and both writes must verify.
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
- **Card internals [S/?].** SD cards don't promise atomic sector writes, and their controllers may cache acknowledged writes.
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
- **While the slots are unavailable:** `SaveSlots` refuses `save()` and `reset()`.
- **Explicit override:** the player can choose "Restart this role" (with its confirmation) from that error. It writes the fresh state to both slots, and both writes must verify, or the error says the card itself has a problem.
- **Beside a valid slot,** a failing slot is ignored as before. At most the one save it may hold is at risk, and refusing would lock the player out over one bad file.
- **After a failed save,** the next save attempt refreshes the saves storage once first. That covers a card pulled and re-inserted mid-game, without any loop or timer.
- **Proven as logic only:** host tests and a targeted mutation check (`engine/tests/test_recovery.cpp`, `mutation_check.py`). Whether a stale FatFs mount reports a failed read rather than a missing file is [HW].

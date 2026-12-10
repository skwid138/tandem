# ADR-0004: Saves use two alternating slots with a checksum, not rename

- Status: Proposed. To be confirmed by the SD-card filesystem research (`docs/research/`), and never by desktop tests alone.
- Date: 2026-12-10

## Context

Each device saves one role's progress on the SD card. Power can be lost at any moment: a flat battery, the power switch, the card pulled out. A save must never leave the player with nothing when a previous good save existed.

The usual desktop pattern, writing a temporary file and renaming it over the old one, relies on rename atomically replacing an existing file (POSIX). FAT on the ESP32 goes through FatFs. FatFs's `f_rename` is believed to fail when the destination exists [S/I, to verify against the ESP-IDF VFS and FatFs sources]. If so, the pattern becomes "delete, then rename", and that leaves a window with no save at all.

## Decision

- Each role has two slot files, `<adventure>/slot0/<role>.sav` and `<adventure>/slot1/<role>.sav`, relative to the saves `Storage` root. The platform chooses that root: `/tandem/saves` on the SD card, and one directory per simulated player on the desktop. The slots sit in separate directories, so their directory entries never share a FAT sector. A torn write of that sector, while a file is closed, then can't damage both slots at once [I; ESP-IDF v5.5.5 FatFs source, embedded research].
- A save record is text: a format line, a sequence number, the adventure and role, the scene, the flags and the items, then a CRC-32 over everything before it.
- **Saving** overwrites the slot that does *not* hold the newest valid record, with the sequence number one higher.
- **Loading** reads both slots, keeps those that parse, have a matching CRC, a known format and the right adventure and role, and uses the one with the higher sequence. If neither is valid, the role starts fresh, and the screen says so if a save file existed.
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

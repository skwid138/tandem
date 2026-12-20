# Deployment

**Status:** a design target, not validated on hardware. Nothing here has run on a device.

The game is standalone firmware. It must build and run without any firmware switcher. The owner's preferred eventual device runs M5Launcher with MeshCore as the resident firmware and this game as a guest. Whether that combination works on a given device is decided and validated in the owner's lab repository (cardputer-lab), not here. This page records what the game must do to be a good guest.

**Provenance.** These requirements come from a read-only review of cardputer-lab's Launcher layout, guides and firmware catalog (2026-12-10). They cite M5Launcher 3.0.0 at `bmorcelli/Launcher` `4b06de6` and its bootloader in `myLibBuilder` `0e6e513`. The source-level claims were checked in that review [V there]. They have not been re-verified in this repository, and none of them has been observed on hardware [HW].

## Deploying as an M5Launcher guest (Cardputer ADV)

- **Image:** ship an app-only `.bin` for Launcher.
  - It starts with byte `0xE9`, has no partition table at 0x8000, and is longer than 0x8010 bytes. Launcher then creates no data partition for it.
  - Never ship a merged image for Launcher. A merged image is only for flashing the game alone onto a test device.
- **Target:** ESP32-S3, 8 MB flash header, no PSRAM, appended image hash. No secure boot, signing, flash encryption or app rollback.
- **Size:** Launcher's slot is the app size rounded up to 64 KiB.
  - With MeshCore resident, at most 0x4B0000 is free, or 0x440000 after another guest was removed.
  - Beside an already installed large guest there may be no room. For example, next to ESP32 Bit Pirate v1.8 (a 0x3E0000 slot plus its 0x70000 `spiffs`), only 0x60000 stays free, so the game can only replace such a guest. Otherwise Launcher shows its layout menu, which must be cancelled.
  - The game image is 724,000 bytes at `e3cae1a` and `911f512` [V: clean builds], a 0xC0000 slot ([embedded-platform.md, Sizes](research/embedded-platform.md#sizes)); each release records its own size.
  - **Budget: an app slot of 0x200000 or less, and the build fails above it.** That leaves room for a second guest in a future layout.
- **Flash partitions:** the game writes and erases no flash partition. It only reads.
  - No SPIFFS, LittleFS or FAT on flash.
  - No OTA or `Update`, and no change to the boot partition or `otadata`.
  - No raw flash or partition-table writes.
  - Never writes or erases NVS, which every firmware on the device shares. NVS is never initialized.
  - Never writes or erases the core-dump partition: a crash's core dump is refused.
- **One flash *configuration* write is outside the game's control: the Quad Enable (QE) bit.**
  - QE is a non-volatile bit in the flash chip's status register that QIO mode needs. Setting it is not a partition write: no byte of any partition changes.
  - ESP-IDF may set it in two places before the game's code runs, and no link-time guard can block either:
    - **The second-stage bootloader, if it is a QIO build.** Under Launcher this is Launcher's bootloader, not the game's. M5Launcher 3.0.0's release image carries the QIO bootloader of its framework build (ESP-IDF v5.5.4, `bootloader_qio_80m`).
    - **The game's own startup** (`esp_flash_init_main`, then the flash driver's `set_io_mode`). The precompiled Arduino-ESP32 3.3.12 libraries run the flash in QIO (`CONFIG_ESPTOOLPY_FLASHMODE_QIO`). The image header says DIO, but the ESP32-S3 app startup doesn't use the header's flash mode.
  - Both read the status register first. **They write only if QE is clear, and neither ever clears it** (ESP-IDF v5.5.5 `spi_flash_chip_generic.c` `spi_flash_common_set_io_mode` with `force_check = false`; `flash_qio_mode.c` `enable_qio_mode`).
  - **So under Launcher, QE is already set when the game starts, and the game writes nothing.** Standalone (the merged test image), a QIO bootloader sets QE, if it is clear, before the game runs.
  - Nothing on the paths checked in ESP-IDF v4.4.7, v5.5.4 or v5.5.5 clears QE, so switching between QIO and DIO firmware doesn't toggle it.
    - Firmware or a host tool that writes the status register directly could clear it.
    - The next boot through a QIO bootloader would then set it again, with one write.
  - At boot the bootloader also clears any block-protection bits set in the status register, keeping QE. That is bootloader behavior, not the game's.
  - **Observing it:** a full flash read doesn't show the status register. Read it in download mode with esptool's `read-flash-status --bytes 2`. That is read-only, but it is a device operation and needs the owner's approval.
    - QE's position depends on the flash vendor. For GigaDevice GD25Q-class parts it is bit 9 of the two-byte value.
    - [V] for the source and binaries; [HW] for the register's value on a given device.
- **SD card:**
  - FAT32 on MBR, mounted without format-on-fail.
  - The game reads and writes only inside its own top-level folder (`/tandem`).
  - It never touches Launcher's files (`/config.conf*`, `/bkp`, `/downloads`, `/Launcher_error.log`), `/firmware`, `/meshcore`, or the card root.
  - No USB mass storage. macOS `._*` files are ignored.
- **Hardware:**
  - The SD card shares SPI with the Cap's SX1262 radio. Drive the radio's chip select (G5) high before any SD access. Never drive G3, G4 or G6, and never write I²C address 0x43 (the Cap's I/O expander).
  - No Wi-Fi, Bluetooth or radio use.
  - Keyboard: the ADV's TCA8418 controller.
- **Boot:**
  - Any software reset or crash restarts the game, not Launcher.
  - To choose another app, power off and on, then press Enter within about 5 s at Launcher's boot screen.
  - An optional "Exit" can use a short timed deep sleep, because Launcher starts on a deep-sleep wake by default. This depends on Launcher's default boot settings [HW].
  - With no card or no content, the game shows an error screen. It never enters a reboot loop.
- **Release record** for every firmware build:
  - asset name, size and SHA-256;
  - Launcher slot plan;
  - image header fields, the image header's flash mode (DIO) and the libraries' runtime flash mode (QIO);
  - toolchain and library pins, and a reproducibility check;
  - a hazard-symbol audit:
    - no flash write or erase function is linked: not the public API, not the ROM routines, and not the driver layer outside the libraries that own it;
    - every remaining internal write path is wrapped by a refusing stub;
    - SD formatting is refused;
    - no OTA, flash-filesystem, Preferences, EEPROM, Wi-Fi or Bluetooth code is linked.

    NVS setter symbols pulled in by a library are allowed only while unreachable, and NVS is never initialized. Every gate is proven by a deliberately broken build that must fail;
  - version `X.Y.Z+g<commit>`, shown on screen and on serial.

  Content and saves are versioned separately on the SD card, so a content update never changes the firmware digest.

  The compiled-content candidate (`cardputer-d2`, version `X.Y.Z-d2+g<commit>`) is a separate image with its own digest and needs its own record and assessment. It reads compiled role packages from the card, made on the host by `tandem-headless compile` (whose report records each package's SHA-256); it writes the same saves in the same places as the default build.
- **Every new firmware digest needs a fresh compatibility assessment** in the lab before it is installed next to a real MeshCore identity. An assessment holds for one Launcher version, one resident build and one layout. A new Launcher version brings its own bootloader, which decides the flash mode at boot.

## Deployment paths

| Path | Use | Notes |
|---|---|---|
| Game alone (flash the merged image) | Early hardware tests on a device with no MeshCore identity | Simplest. Defeats the device's MeshCore purpose, so it is for testing only. |
| Launcher + the game, no MeshCore | Validating guest behavior with no identity at risk | Recommended before any admission next to MeshCore. |
| Launcher + MeshCore + the game | The owner's preferred configuration | Needs the lab's admission process at the exact firmware digest. |

Writing firmware to any device needs the owner's approval each time.

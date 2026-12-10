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
  - **Budget: an app slot of 0x200000 or less, and the build fails above it.** That leaves room for a second guest in a future layout.
- **Flash:** the game touches no flash partition:
  - no SPIFFS, LittleFS or FAT on flash;
  - no OTA or `Update`, and no change to the boot partition or `otadata`;
  - no raw flash or partition-table writes;
  - never writes or erases NVS, which every firmware on the device shares;
  - never erases the core-dump partition.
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
  - image header fields;
  - toolchain and library pins, and a reproducibility check;
  - a hazard-symbol audit:
    - no flash write or erase function is linked: not the public API, not the ROM routines, and not the driver layer outside the libraries that own it;
    - every remaining internal write path is wrapped by a refusing stub;
    - SD formatting is refused;
    - no OTA, flash-filesystem, Preferences, EEPROM, Wi-Fi or Bluetooth code is linked.

    NVS setter symbols pulled in by a library are allowed only while unreachable, and NVS is never initialized. Every gate is proven by a deliberately broken build that must fail;
  - version `X.Y.Z+g<commit>`, shown on screen and on serial.

  Content and saves are versioned separately on the SD card, so a content update never changes the firmware digest.
- **Every new firmware digest needs a fresh compatibility assessment** in the lab before it is installed next to a real MeshCore identity.

## Deployment paths

| Path | Use | Notes |
|---|---|---|
| Game alone (flash the merged image) | Early hardware tests on a device with no MeshCore identity | Simplest. Defeats the device's MeshCore purpose, so it is for testing only. |
| Launcher + the game, no MeshCore | Validating guest behavior with no identity at risk | Recommended before any admission next to MeshCore. |
| Launcher + MeshCore + the game | The owner's preferred configuration | Needs the lab's admission process at the exact firmware digest. |

Writing firmware to any device needs the owner's approval each time.

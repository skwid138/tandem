# Security policy

## Reporting a vulnerability

**Do not open a public issue for a security problem.**

Report it through GitHub's private vulnerability reporting: [open a private report](https://github.com/skwid138/tandem/security/advisories/new), or choose **Report a vulnerability** on the repository's security tab ([how it works](https://docs.github.com/en/code-security/how-tos/report-and-fix-vulnerabilities/report-privately)). The report stays private between you and the repository's maintainers. You will receive an acknowledgement within 7 days.

Please include what is affected (component and commit), how to reproduce it, and what an attacker gains. Use a minimal, neutral reproduction: never send personal adventure content, saves or device logs.

## What is in scope

Tandem reads files that someone else may have written, so these matter most:

- **Content loading:** the engine's TOML loader and rules (`engine/`) must reject malformed, oversized or deeply nested content with an error screen. A crash, hang, out-of-bounds access or undefined behavior on any input is a vulnerability.
- **Save files:** a corrupt or crafted save must be rejected, never trusted (`engine/src/save.cpp`, [ADR-0004](docs/adr/0004-save-slots.md)).
- **Paths:** content and saves must stay inside their directories on the desktop (`platform/host/`) and under `/tandem` on the SD card (`firmware/cardputer/src/sd_paths.cpp`).
- **Firmware safety gates:** anything that lets the firmware write the device's flash or NVS, format the SD card, or start Wi-Fi or Bluetooth despite the build's gates ([firmware/cardputer/README.md](firmware/cardputer/README.md#what-every-build-checks)).
- **The content validator** (`tools/validate/`): it reads untrusted TOML too.
- **CI and supply chain:** the workflows in `.github/` and the pinned dependencies.

Out of scope: puzzle difficulty or spoilers, and the behavior of third-party libraries that is not reachable through Tandem (report those upstream).

The hardware-session scripts (`device_gate.py`, `factory_backup.py`, `card_check.py`, `card_manifest.py` and `status_summary.py` in `firmware/cardputer/scripts/`) assume a trusted operator on a trusted Mac. Their records (the target record, the factory backup record, card records and manifests) are checked for consistency with each other and with the files and devices they describe, not for authenticity: nothing is signed, so evidence made up by someone who can already write the evidence folder is out of scope. A way past a check through inputs the operator didn't deliberately fabricate (a malformed record, an unusual path, esptool's or `diskutil`'s output) is in scope, as are the build's gates above.

## Supported versions

Tandem has no releases yet. Fixes go to `main`.

# ADR-0002: The engine draws into its own framebuffer; platforms only present it

- Status: Accepted
- Date: 2026-12-10

## Context

The game must run on the Cardputer ADV (ESP32-S3, 240 × 135 ST7789 display, no PSRAM [S: cardputer-lab hardware reference]) and in a desktop simulator that shows two players side by side. Tests need screenshots and pixel checks without a window. The engine must not depend on Arduino, M5Stack libraries, MeshCore or the firmware switcher.

## Options considered

1. **Draw with M5GFX on both sides.** M5GFX/LovyanGFX can render to an SDL window on the desktop [I, unverified]. The simulator would run the device's own drawing code. But it ties the engine to M5GFX's API, its fonts and its build, and headless tests would need its SDL backend too.
2. **An abstract drawing interface (fillRect, drawText, drawImage) implemented per platform.** Each backend renders text with its own font, so the simulator would not match the device pixel for pixel, and every primitive has to be implemented twice.
3. **The engine renders into a 240 × 135 RGB565 framebuffer, using its own bundled bitmap font.** A platform delivers key events and the elapsed time, and copies the finished frame to its screen.

## Decision

Option 3. Platforms implement three small things: present a `Framebuffer`, deliver `KeyEvent`s, and provide `Storage`. The engine does all layout, text and drawing.

## Consequences

- The simulator, the headless runner and the device show identical pixels, and screenshots and tests need no display.
- 64,800 bytes of RAM hold the frame on the device. That fits the ESP32-S3's internal SRAM, but it is allocated once at startup, never on the stack.
- The engine ships its own font (permissively licensed, provenance recorded) and needs a text renderer and word wrapper. Both are small.
- Images (later) are decoded by the engine into the framebuffer, from a simple format the engine reads itself.
- On the device, M5GFX (or whatever display library the firmware uses) only pushes the frame. That is an embedded-adapter decision, recorded with the firmware build.
- Full-frame pushes cost SPI time on every redraw. The engine redraws only when `needsRender()` says so. Partial updates are an optimization to make only if measurements on the device show a need [HW].

# Native test build: the test protocol against the firmware on a virtual board

Can a host rehearse an instrumented hardware session, with the test build's protocol (version 2, [test-build.md](test-build.md)) driving the real firmware code, without a device? `tandem-fw-native-test` answers that: the test build's sources on the native harness's virtual board ([native-firmware.md](native-firmware.md), [firmware/native-experiment](../../firmware/native-experiment/README.md)), with the serial port bridged to a host.

Labels: **[V]** verified against a cited primary source or measured here · **[S]** secondary source · **[I]** inference · **[HW]** needs physical validation · **[?]** unresolved. Every result here is **NATIVE**: the firmware's logic against a model of the board, never the device.

## Status

| State | What |
|---|---|
| Implemented | `tandem-fw-native-test` and `tandem-fw-native-test-d2` (CMake targets in `firmware/native-experiment`, built when the firmware tree has `src/test_hooks/`): the test build's sources on the virtual board, with the serial port on stdin/stdout. Its host-side driver is native stage C ([native-stage-c.md](native-stage-c.md)) |
| Automatically validated | Through stage C on both content backends: `native_stage_c_toml` and `native_stage_c_d2`, registered with CTest; where they run: the [harness README, "Tests and CI"](../../firmware/native-experiment/README.md#tests-and-ci) |
| Hardware-validated | **Nothing.** The test build has never run on a device |

## How it is built

**What is compiled.** `src/test_hooks/test_main.cpp`, which includes `main.cpp` unchanged, plus `test_protocol.cpp` and the other firmware sources, all as the `cardputer-test` env compiles them. No file in `firmware/cardputer/src` changes.

**The seams.** On the device the env links with `-Wl,--wrap` for `loop`, `drainKeyEvents`, `showMessage` and `presentFrame`. macOS's ld64 has no `--wrap`. So the native build gets the same effect in two steps, in `CMakeLists.txt` and `harness/test_build_seams.cpp`:
- The calling file is compiled with the wrapped name redefined: `drainKeyEvents=native_wrap_drainKeyEvents` for `keyboard.cpp`, and `showMessage=…` and `presentFrame=…` for `test_main.cpp`, where `main.cpp` makes those calls. The header's declaration and the call both get the new name.
- `test_build_seams.cpp` defines the `native_wrap_*` functions. Each calls `test_main.cpp`'s `__wrap_` function by its exact symbol name (an asm label, as `test_main.cpp` names it).
- The same file defines the `__real_` symbols `test_main.cpp` calls back, as calls to the original functions.
- `harness/bridge.cpp` calls `__wrap__Z4loopv` where Arduino's loop task would call `loop()`.

Object libraries keep the renames out of `tandem-fw-native`. The fake `Arduino.h` now declares `HWCDCSerial` and `#define Serial HWCDCSerial`, as Arduino-ESP32 does with USB CDC on boot (`HardwareSerial.h:444` in 3.3.12), because `test_main.cpp` redefines `Serial`. It also gains `vprintf` and `setTxBufferSize`'s return value, which the glue uses.

**The bridge** (`harness/bridge.cpp`):
- **The port.** The board's USB serial port is connected to stdin/stdout (`--serial-stdio`, which stage C uses). A write blocks while the host doesn't read, as on a pipe.
- **Time.** Virtual time moves only in `delay()`, but a host talks in real time. The bridge therefore paces the loop: with `--pace F`, virtual time runs at most F times the wall clock.
  - `F = 1`, the default, is the device's speed.
  - `F = 10` keeps a session fast while status lines stay rare (one per 10 s period means one per second of wall time).
  - `--pace 0` runs free, thousands of times real time. That suits a scripted host that answers at once. Left idle, it prints a status line every few milliseconds.
  - Computation takes no virtual time, so the firmware's `ms=` values are virtual.
- **`reset`.** `esp_restart()` re-executes the process on the same card with `reset=sw` and the next boot id, keeping its stdin/stdout. The host's connection survives.
  - A new process is a cold board: RAM, the virtual clock and the keyboard controller start over. The real TCA8418 keeps its registers over a software reset ([native-firmware.md](native-firmware.md#n3-the-overflow-flag-may-not-be-raised-open-datasheet-question)).
  - Whether the device's USB Serial/JTAG console survives a software reset is [?][HW].

## What the native run proves about the device build, and what it doesn't

**Proves** (NATIVE):
- **The code under test.** It is the test build's own glue and protocol code (`test_main.cpp`, `test_protocol.cpp`), compiled by the host compiler around the unchanged `main.cpp`.
- **Answers to a host.** That code answers a host speaking version 2 over a byte stream, with status lines interleaved, as the spec says.
- **The key path.** Injected keys travel the keyboard-controller path: the wrapped drain, `decodeKeyEvent`, M5Cardputer's table, `KeyTranslator`, `handle()` and then the engine.
- **Frames.** `frame` and `dump` agree with each other and with tandem-headless.
- **Save and resume.** Through the firmware's `SdStorage` over the board's card, they survive a reboot.

**Doesn't prove:**
- **The device's link.** The native renames reach only the callers listed in `CMakeLists.txt`. `--wrap` reaches every undefined reference in the link. A new caller in another file would be wrapped on the device and not natively. On the device, the test build's gate (`image_check.py`) checks that all four wraps are linked. Nothing checks the native renames' coverage.
- **The device's compiler and memory layout.** The host compiler (Apple clang on arm64, GCC on Linux x86-64) replaces xtensa GCC 14.2.0, with the device's unsigned `char` (`-funsigned-char`). `mem`'s `heap_start` is a host address, and the heap figures come from the board's model.
- **USB Serial/JTAG:**
  - The host here drains every byte at once. So the 512 B headroom rule never binds, and `dump` throughput is not measured [HW].
  - Nothing here shows whether the console survives `esp_restart()`.
- **Timing.** `ms=` values are virtual, and computation is free.
- **The real TCA8418.** Its own events and its state across a reset are not covered: the model starts empty at each boot.
- **Hardware.** The panel's memory, FAT and the card.
- **The test build's image separation and gate.** Not exercised here.
- **Any figure as release evidence.** A device run of the test build would be HW-INST, and this is less.

## Provenance

- 2026-12-20 and 2026-12-21, macOS on Apple silicon, Apple clang 21, CMake 4.5, debug builds; M5GFX 0.3.1, M5Unified 0.3.1 and M5Cardputer 1.2.0 (`2d4fa66`; its metadata says 1.1.1), installed by PlatformIO Core 6.2.0 into the checkout's own `.pio/libdeps`.
- Without the `drainKeyEvents` rename (the seam above) no injected key reaches the firmware, and stage C fails 36 cases [V, NATIVE]: the seam is load-bearing.

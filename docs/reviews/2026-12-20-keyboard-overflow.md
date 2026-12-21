# Review: the keyboard FIFO overflow fix (2026-12-20)

- **Change:** after a keyboard FIFO overflow the reader forgot held keys *before* applying the poll's batch, so a press in that batch could outlive a release that was lost: a latched modifier or a repeating key. Overflow detection was the chip's OVR_FLOW_INT flag alone, which may never be raised with CFG = 0 ([#35](https://github.com/skwid138/tandem/issues/35)).
- **Snapshots, named by commit subject:**
  - **Round 1:** the first four commits, up to "docs(firmware): the full-FIFO rule's cost and residual risk, stated precisely". One independent reviewer covered firmware correctness, the chip's semantics and the tests.
  - **Round 2:** the branch up to "docs(firmware): the keyboard reader runs with an inherited CFG". Two independent reviewers took one lens each, on the same snapshot and without shared findings:
    - **E:** embedded correctness and documentation;
    - **T:** tests.
- **Verification:**
  - every finding was checked before acting;
  - every new test was run against the mutant it targets.

## Outcome

- **No blocker.** With OVR_FLOW_M = 0 the chip keeps the oldest events and loses the newest [V: SCPS215G §8.3.1.4, Table 6]. So applying the batch, then releasing every key, is correct.
  - The reviewers built scenarios for events during the drain, a flag raised after the status read, partial I²C reads and an inherited OVR_FLOW_M = 1. None was worse than the old order.
  - Ordinary polls are unchanged.
- **The findings were test gaps and documentation.** After the first four commits no firmware code changed, only comments.
- **Fixes:**
  - "test(firmware): an overflow flag with a short FIFO, and two keys in one column" (round 1);
  - "docs(firmware): the keyboard reader runs with an inherited CFG" (round 1 and the owner's request);
  - "test(firmware): pin the overflow reader's late flag, key ids and reset" and "docs(firmware): the keyboard reader's residual risks, from the reviews" (round 2).
- **After the fixes** (Apple clang):
  - Firmware host tests: 103/103 (85 before the change).
  - Conditional mutation check of `drainKeyEvents`, `applyKeyBatch` and `KeyTranslator::reset`: 45 mutants, 41 killed and 4 survived:
    - 3 are equivalent: D10 (an empty FIFO reads 0, which decodes to nothing), D11 (continuing after a failed pop sees the same events) and A10 (a transposed key id is still unique);
    - 1 is a pre-existing gap, D18 (an INT_STAT write failure is ignored).
  - Round 1's own 13-mutant check: 12 killed, 1 equivalent.
  - A board-level simulation outside this repository reproduced both defects before the change and neither after. It models the board, not the device.
  - Firmware: all four environments build with 0 warnings. Static RAM and the loop's stack bound are unchanged, and each app grows by 16 B.

| # | Finding | Severity | Verified | Disposition |
|---|---|---|---|---|
| 1-F1 | No test raised OVR_FLOW_INT with fewer than ten events queued. Dropping the flag from the overflow predicate passed every test | should-fix | yes, mutant | **Fixed:** test |
| 1-F2 | No test told two keys in one column apart. A key id that ignored the row passed | nit | yes, mutant | **Fixed:** test, later widened to every key (T-3) |
| 1-F3 | The docs said enabling the flag through CFG would close the residual window. Per the erratum that needs OVR_FLOW_M = 1, which makes the chip lose the oldest events instead, so the release would have to move back before the batch | should-fix | yes, §8.6.4.1 and Table 6 | **Fixed:** docs, and the comment by the release |
| 1-F4 | The residual risk covered only the case without a flag | nit | yes | **Fixed:** with the flag, the loss is seen one poll late |
| 1-F5 | A failed KEY_EVENT_A read can't tell whether the chip popped the event | pre-existing | yes, by reading | **Documented** with E-S3 and T-7. Changing the behavior is a follow-up on #35 |
| 1-F6 | The serial overflow line also prints for a full batch with nothing lost | nit | yes | **Documented.** The line keeps its text, since device logs already count it |
| 1-F7 | The RESET pin was cited as §8.4.1 | nit | yes | **Fixed:** Pin Functions and §6.7 |
| Owner | The docs said CFG is left at its reset value. In fact it is inherited from whatever ran before a software reset, and the order assumes OVR_FLOW_M = 0 | should-fix | yes: §8.4.1; Launcher 3.0.0 and Adafruit_TCA8418 1.0.2 source | **Fixed:** docs and comments. Still no CFG write |
| E-S1 | "CFG survives an ESP32 reset" was labelled [V], though it depends on how the board wires RESET | should-fix | yes | **Fixed:** [I], and narrowed to software resets |
| E-S2 | 50 µs is the GPIO-input debounce; the keypad is scanned every 25 ms. So events of one scan plausibly arrive back to back | should-fix | yes, §8.6.2.15 | **Fixed,** including an older table row and source 6 |
| E-S3 | After a failed pop from an overflowed FIFO, the rest is read on the next poll without the overflow, so a lost release among them can latch | should-fix | yes, by tracing the code | **Documented** as a residual risk. A behavior change is outside this fix |
| E-S4 | The validation plan would fail the documented cost. Stage 3 also pointed to a soak after a Launcher start that stage 7 doesn't have | should-fix | yes | **Fixed:** the cost is recorded, not failed, and the plan says no stage covers that soak yet |
| E-S5, E-N2–N4, E-N6 | `enableInterrupts()` keeps bits already set; citations (§8.6.2, §8.6.2.1); the erratum concerns the interrupt, not the flag; an unconditional comment in `main.cpp` | nit | yes | **Fixed** |
| E-N1 | A loss just after a full poll's status read is counted twice | nit | yes, by tracing the code | **Documented** |
| E-N7, T-9 | No test pinned that CFG is never written, or that an empty poll costs two reads | nit | yes | **Fixed:** tests |
| T-1 | The late-flag path was untested. Clearing every status bit, or reading the count before the status, passed every test | should-fix | yes, mutants D13 and D17 | **Fixed:** test, and a comment that the order matters |
| T-2 | The count register's mask and the ten-pop bound were unpinned | should-fix | yes, D6 and D7 | **Fixed:** tests |
| T-3 | The key id was pinned on one axis only | should-fix | yes, A8 and A9 | **Fixed:** all 55 other keys |
| T-4 | The poll's time passed to `press` was unpinned. With time 0, the first repeat would fire on the press's own pass on the device | should-fix | yes, A13 | **Fixed:** test |
| T-5 | `reset()` forgetting Fn, Alt and Opt was unpinned | should-fix | yes, R4–R6 | **Fixed:** test |
| T-6–T-8 | The fake chip's assumptions were unlabelled: a push always sets K_INT, a failed read pops nothing, and which overflow behavior each mode follows | should-fix, nit | yes | **Fixed:** comments, and a test that an INT_STAT of 0 doesn't stop the drain |
| T-10 | No test fails an INT_STAT write (D18) | pre-existing nit | yes | **Not changed:** outside this fix |

## Not changed, by design

- **No CFG write,** as the owner decided.
- **No change** to the stuck-interrupt recovery or to how a failed pop is handled.
- **The serial overflow line keeps its text.**

## Outside the diff (recorded, not acted on)

- Registers besides CFG are inherited too: GPI event mode, the GPIO interrupt enables, key lock and debounce disable. Setup writes only the keypad matrix [I].
- G11 (INT) is read without the ESP32's internal pull-up, and the board's pull-up is [?].
- The device has logged the stuck-interrupt recovery line, cause unknown [HW] (docs/keyboard.md, limitations).

## Not covered

- **The device:** these remain [HW], so #35 stays open until a device check:
  - whether the chip raises OVR_FLOW_INT with CFG = 0;
  - which CFG it starts with after Launcher;
  - whether nothing stays held after fast typing.

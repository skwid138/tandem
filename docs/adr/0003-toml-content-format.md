# ADR-0003: Content is TOML, parsed by the engine and checked by a Python validator

- Status: Accepted. Device-side cost to be confirmed by the embedded build ([HW] size and RAM).
- Date: 2026-12-10

## Context

The owner and an AI assistant will write most of the content: scenes, text, choices and puzzles. The files must be readable and editable without C++, and must allow comments and multi-line prose. LLM-written content will contain mistakes, so a validator has to catch broken references. The device reads content from the SD card.

## Options considered

- **JSON:** no comments, and multi-line prose has to be escaped. Unpleasant to write by hand.
- **YAML:** pleasant to write, but whitespace-sensitive and full of surprises, and parsers are heavy on the device and outside Python's standard library.
- **A custom narrative format:** a second parser to maintain on each side, and it tends to grow into a scripting language.
- **TOML:** comments, multi-line strings, an unambiguous specification, `tomllib` in Python's standard library, and toml++, a header-only C++17 parser that works without exceptions.
- **TOML written by hand, compiled on the host into a compact pack for the device:** smaller on the device, but every content edit then needs a build step before playing.

## Decision

TOML 1.0, as specified in [`docs/content-format.md`](../content-format.md). The engine parses it at load time with toml++ v3.4.0 (vendored, `TOML_EXCEPTIONS=0`) on the desktop and on the device. `tools/validate` checks it in Python with the standard library only.

## Consequences

- Authors edit text files, and the simulator can reload them without a build step.
- Game rules exist only in the C++ engine. The validator checks structure and references and does not play the game. Progression is tested by running walkthroughs through the engine.
- Every check in the validator duplicates the spec, not the engine's logic. Where both must agree (text normalization, identifier syntax), the spec is the single source and both sides test it.
- **Review (2026-12-10):**
  - Parsing needs about 6.5–8× the file's size in heap on the desktop, and about 1 KB of stack per nesting level.
  - toml++ v3.4.0 asserts on some malformed inputs. So the format sets file-size and nesting limits (content-format.md, "Size limits"), and toml++ is configured for the device (charconv number parsing, a small nesting cap).
- toml++ adds flash size and parse-time RAM on the device. If the measured cost is too high, the fallback is the host-compiled pack. Only the engine's loader changes, and the authoring format stays the same.

## Update (2026-12-14)

- **toml++ is v3.5.1,** not v3.4.0: review round 1 found that v3.4.0 aborts, or has undefined behavior, on some malformed inputs, and the engine was upgraded ([review record](../reviews/2026-12-10-round-1.md), [third_party/PROVENANCE.md](../../third_party/PROVENANCE.md)). v3.5 also accepts TOML 1.1 syntax; content stays TOML 1.0, which the validator enforces on the Pythons it supports: Python 3.15's `tomllib` also reads TOML 1.1, so the validator requires 3.12–3.14 ([content-format.md](../content-format.md#size-limits), [validator README](../../tools/validate/README.md)) [V: `tools/validate/pyproject.toml`; `tomllib` checked on Python 3.14.10 and 3.15.2, 2026-12-14].
- **Device cost so far:** toml++'s implementation is 48,071 B of the engine's 107,638 B of flash in the game build's link map at `911f512`, plus 20,734 B of libstdc++'s floating-point `from_chars`, which only its number parsing uses [V, link map] ([embedded-platform.md, Sizes](../research/embedded-platform.md#sizes)). Parse-time RAM on the device is still [HW].

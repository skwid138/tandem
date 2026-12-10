# Vendored third-party code

Each library is vendored unmodified at a pinned release tag. Update one only on purpose: change the tag, the URL and the hash here in the same commit.

| Library | Version | Files | Source | SHA-256 | License | Vendored |
|---|---|---|---|---|---|---|
| toml++ | v3.5.1 (tag commit `efd80e03356af65c7d4e61c56ffb326b34f8d0f4`) | `tomlplusplus/toml.hpp` | https://raw.githubusercontent.com/marzer/tomlplusplus/v3.5.1/toml.hpp | `5825db469880415c1698c6f4fa3197b68cd0d14aafcc73abc3703fb5dfe7091a` | MIT (`tomlplusplus/LICENSE`, sha256 `529bc390…6d8`, unchanged since v3.4.0) | 2026-12-10 |
| doctest | v2.4.11 | `doctest/doctest.h` | https://raw.githubusercontent.com/doctest/doctest/v2.4.11/doctest/doctest.h | `44faa038e9c3f9728efbda143748d01124ea0a27f4bf78f35a15d8fab2e039fb` | MIT (`doctest/LICENSE.txt`, sha256 `0fe0b331…adc5`) | 2026-12-10 |

- **toml++** parses the TOML content files on the desktop and on the device ([ADR-0003](../docs/adr/0003-toml-content-format.md)). It is built with `TOML_EXCEPTIONS=0`; the engine's other settings are in `engine/src/toml_config.hpp`.
  - **Why v3.5.1 (2026-12-10, review round 1, S1/S2):** v3.4.0 asserts in a Debug build, and has undefined behavior in a Release build, on 2–6-byte malformed inputs (`[=`, `[\n`, `[.`, `[é`, `[[[`, `a=[1,}`, `s=[}`), and overflows the stack on a table header or key with 100,000 dotted parts. v3.5.1 reports a parse error for each, in Debug and Release, under ASan and UBSan [V: `engine/tests/test_toml_hardening.cpp`]. v3.5.1 has no code changes from v3.5.0 (upstream CHANGELOG).
  - **Behavior change:** v3.5 parses TOML 1.1 (inline tables across lines, trailing commas, `\e` and `\xHH` escapes), with no switch back to 1.0. The validator's Python 3.12 `tomllib` reads TOML 1.0, so a file using 1.1 syntax loads in the engine but fails validation.
- **doctest** is used by host tests only. It never goes into firmware.

Check the files:

```sh
shasum -a 256 third_party/tomlplusplus/toml.hpp third_party/doctest/doctest.h
```

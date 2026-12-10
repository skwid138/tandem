# Vendored third-party code

Each library is vendored unmodified at a pinned release tag. Update one only on purpose: change the tag, the URL and the hash here in the same commit.

| Library | Version | Files | Source | SHA-256 | License | Vendored |
|---|---|---|---|---|---|---|
| toml++ | v3.4.0 | `tomlplusplus/toml.hpp` | https://raw.githubusercontent.com/marzer/tomlplusplus/v3.4.0/toml.hpp | `6b5172ad4dd6519aec67b919181fa7a38a2234131e5b2afa232dfe444819783e` | MIT (`tomlplusplus/LICENSE`, sha256 `529bc390…6d8`) | 2026-12-10 |
| doctest | v2.4.11 | `doctest/doctest.h` | https://raw.githubusercontent.com/doctest/doctest/v2.4.11/doctest/doctest.h | `44faa038e9c3f9728efbda143748d01124ea0a27f4bf78f35a15d8fab2e039fb` | MIT (`doctest/LICENSE.txt`, sha256 `0fe0b331…adc5`) | 2026-12-10 |

- **toml++** parses the TOML content files on the desktop and on the device ([ADR-0003](../docs/adr/0003-toml-content-format.md)). It is built with `TOML_EXCEPTIONS=0`.
- **doctest** is used by host tests only. It never goes into firmware.

Check the files:

```sh
shasum -a 256 third_party/tomlplusplus/toml.hpp third_party/doctest/doctest.h
```

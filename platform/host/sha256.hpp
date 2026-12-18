#pragma once

// SHA-256 (FIPS 180-4), for the provenance the package compiler records:
// the digests of each role's TOML and package, which anyone can check with
// `shasum -a 256`. Host only; the device checks packages with its own CRCs
// and digest (package.hpp).

#include <string>
#include <string_view>

namespace tandem::host {

// The digest of `data` as 64 lowercase hex digits.
std::string sha256Hex(std::string_view data);

}  // namespace tandem::host

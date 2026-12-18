#pragma once

// The authoring loop for compiled roles, host only. Authors keep editing
// TOML; the simulator, the headless runner and the tests play exactly what
// the device would, the compiled package through the device's reader,
// because a package read through this storage is compiled from the TOML
// beside it on every read whose TOML changed. Nothing is written: the TOML
// stays the only file an author touches, and a stale package can't be
// played by mistake.

#include <map>
#include <string>

#include "loader.hpp"
#include "package_writer.hpp"
#include "tandem/storage.hpp"

namespace tandem::host {

// The package for "<dir>/<stem>.tpk", compiled from `from`'s TOML: the role
// of <dir>/adventure.toml whose file is "<stem>.toml". False, with the
// compiler's message, if there is no such role or it doesn't compile.
bool compilePackageAt(Storage& from, const std::string& tpkPath, std::string& package, std::string& error,
                      const detail::RoleLimits& limits = compiledRoleLimits());

// TOML first: a ".tpk" whose role TOML is on the inner storage is always
// answered from that TOML, compiled (and kept until the TOML changes). If
// that TOML doesn't compile, the read fails (Failed), with the compiler's
// message in lastError(), and never falls back to a package on the medium.
// A ".tpk" with no TOML beside it, and everything else, goes to the inner
// storage.
class CompilingStorage final : public Storage {
 public:
  explicit CompilingStorage(Storage& inner, detail::RoleLimits limits = compiledRoleLimits())
      : inner_(inner), limits_(limits) {}

  ReadResult read(const std::string& path, std::size_t maxBytes) override;
  bool write(const std::string& path, const std::string& data) override { return inner_.write(path, data); }
  bool refresh() override { return inner_.refresh(); }
  ListResult listDirectories(const std::string& path, std::size_t maxEntries) override {
    return inner_.listDirectories(path, maxEntries);
  }

  // The compiler's message for the last package read that couldn't be
  // made; empty once a package read is answered again.
  const std::string& lastError() const { return lastError_; }
  int compilations() const { return compilations_; }

 private:
  enum class Made { Ok, NoSource, Failed };
  Made compiled(const std::string& path, const std::string*& bytes);

  struct Entry {
    std::string sources;  // adventure.toml and the role file, as compiled
    std::string package;
  };
  Storage& inner_;
  detail::RoleLimits limits_;
  std::map<std::string, Entry> cache_;
  std::string lastError_;
  int compilations_ = 0;
};

}  // namespace tandem::host

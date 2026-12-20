// The authoring loop for compiled roles. See compiling_storage.hpp.

#include "compiling_storage.hpp"

#include <cstring>
#include <utility>

#include "content.hpp"

namespace tandem::host {

namespace {

bool endsWith(const std::string& s, const char* suffix) {
  const std::size_t n = std::strlen(suffix);
  return s.size() > n && s.compare(s.size() - n, n, suffix) == 0;
}

// "<dir>/<stem>.tpk" -> dir, "<stem>.tpk".
bool split(const std::string& tpkPath, std::string& dir, std::string& packageFile) {
  if (!endsWith(tpkPath, ".tpk")) {
    return false;
  }
  const std::size_t slash = tpkPath.rfind('/');
  dir = slash == std::string::npos ? std::string() : tpkPath.substr(0, slash);
  packageFile = slash == std::string::npos ? tpkPath : tpkPath.substr(slash + 1);
  return true;
}

}  // namespace

bool compilePackageAt(Storage& from, const std::string& tpkPath, std::string& package, std::string& error,
                      const detail::RoleLimits& limits) {
  std::string dir;
  std::string packageFile;
  if (!split(tpkPath, dir, packageFile)) {
    error = tpkPath + ": not a package path";
    return false;
  }
  detail::Adventure adventure;
  if (!detail::loadAdventure(from, dir, adventure, error) || !packageNamesDistinct(adventure, dir, error)) {
    return false;
  }
  // The device finds a role's package by its file name (packageFileFor),
  // so the role is the one adventure.toml names with that file.
  const detail::RoleInfo* info = roleForPackage(adventure, packageFile);
  if (info == nullptr) {
    error = detail::contentPath(dir, "adventure.toml") + ": no role is staged as '" + packageFile + "'";
    return false;
  }
  return compileRole(from, dir, info->id, package, error, nullptr, limits);
}

CompilingStorage::Made CompilingStorage::compiled(const std::string& path, const std::string*& bytes) {
  std::string dir;
  std::string packageFile;
  if (!split(path, dir, packageFile)) {
    return Made::NoSource;
  }
  // The sources as they are now, each read once: a change since the last
  // compile compiles again, as an author's save in an editor should, and
  // the compile reads the very bytes the cache is keyed by.
  ReadOnce sources(inner_);
  const std::string manifestPath = detail::contentPath(dir, "adventure.toml");
  const ReadResult manifest = sources.read(manifestPath, detail::kMaxAdventureFileBytes);
  if (manifest.status == ReadResult::Status::Failed) {
    lastError_ = manifestPath + ": the file can't be read";
    return Made::Failed;
  }
  if (manifest.status == ReadResult::Status::Missing) {
    return Made::NoSource;
  }
  detail::Adventure adventure;
  std::string error;
  const detail::RoleInfo* info = nullptr;
  if (detail::loadAdventure(sources, dir, adventure, error)) {
    info = roleForPackage(adventure, packageFile);
    if (info == nullptr) {
      return Made::NoSource;
    }
  }
  // An adventure.toml that doesn't load is the compiler's to report.
  ReadResult role;
  if (info != nullptr) {
    const std::string rolePath = detail::contentPath(dir, info->file);
    role = sources.read(rolePath, limits_.maxBytes);
    if (role.status == ReadResult::Status::Failed) {
      lastError_ = rolePath + ": the file can't be read";
      return Made::Failed;
    }
    if (role.status == ReadResult::Status::Missing) {
      return Made::NoSource;
    }
  }
  const std::string key = manifest.data + '\0' + role.data;
  auto it = cache_.find(path);
  if (it != cache_.end() && it->second.sources == key) {
    lastError_.clear();
    bytes = &it->second.package;
    return Made::Ok;
  }
  std::string package;
  ++compilations_;
  // A source over its limit (TooLarge) is the compiler's to report too.
  if (!compilePackageAt(sources, path, package, lastError_, limits_)) {
    // TOML first: when the TOML is there but doesn't compile, the error is
    // the answer, never an older package that happens to be on the medium.
    // The platform shows lastError() to the author.
    if (it != cache_.end()) {
      cache_.erase(it);
    }
    return Made::Failed;
  }
  lastError_.clear();
  Entry& e = cache_[path];
  e.sources = key;
  e.package = std::move(package);
  bytes = &e.package;
  return Made::Ok;
}

ReadResult CompilingStorage::read(const std::string& path, std::size_t maxBytes) {
  if (!endsWith(path, ".tpk")) {
    return inner_.read(path, maxBytes);
  }
  const std::string* bytes = nullptr;
  switch (compiled(path, bytes)) {
    case Made::Ok: {
      ReadResult r;
      if (bytes->size() > maxBytes) {
        r.status = ReadResult::Status::TooLarge;
        return r;
      }
      r.status = ReadResult::Status::Ok;
      r.data = *bytes;
      return r;
    }
    case Made::Failed: {
      ReadResult r;
      r.status = ReadResult::Status::Failed;
      return r;
    }
    case Made::NoSource:
      break;
  }
  return inner_.read(path, maxBytes);  // a package on the medium, or Missing
}

}  // namespace tandem::host

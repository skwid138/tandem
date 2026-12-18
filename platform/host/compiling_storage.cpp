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

// "<dir>/<stem>.tpk" -> dir, "<stem>.toml".
bool split(const std::string& tpkPath, std::string& dir, std::string& roleFile) {
  if (!endsWith(tpkPath, ".tpk")) {
    return false;
  }
  const std::size_t slash = tpkPath.rfind('/');
  dir = slash == std::string::npos ? std::string() : tpkPath.substr(0, slash);
  const std::string file = slash == std::string::npos ? tpkPath : tpkPath.substr(slash + 1);
  roleFile = file.substr(0, file.size() - 4) + ".toml";
  return true;
}

const detail::RoleInfo* roleWithFile(const detail::Adventure& adventure, const std::string& file) {
  for (const detail::RoleInfo& r : adventure.roles) {
    if (r.file == file) {
      return &r;
    }
  }
  return nullptr;
}

}  // namespace

bool compilePackageAt(Storage& from, const std::string& tpkPath, std::string& package, std::string& error,
                      const detail::RoleLimits& limits) {
  std::string dir;
  std::string roleFile;
  if (!split(tpkPath, dir, roleFile)) {
    error = tpkPath + ": not a package path";
    return false;
  }
  detail::Adventure adventure;
  if (!detail::loadAdventure(from, dir, adventure, error)) {
    return false;
  }
  const detail::RoleInfo* info = roleWithFile(adventure, roleFile);
  if (info == nullptr) {
    error = detail::contentPath(dir, "adventure.toml") + ": no role has the file '" + roleFile + "'";
    return false;
  }
  return compileRole(from, dir, info->id, package, error, nullptr, limits);
}

CompilingStorage::Made CompilingStorage::compiled(const std::string& path, const std::string*& bytes) {
  std::string dir;
  std::string roleFile;
  if (!split(path, dir, roleFile)) {
    return Made::NoSource;
  }
  // The sources as they are now: a change since the last compile compiles
  // again, as an author's save in an editor should.
  const ReadResult adventure = inner_.read(detail::contentPath(dir, "adventure.toml"), detail::kMaxAdventureFileBytes);
  const ReadResult role = inner_.read(detail::contentPath(dir, roleFile), limits_.maxBytes);
  if (adventure.status == ReadResult::Status::Failed || role.status == ReadResult::Status::Failed) {
    lastError_ = detail::contentPath(dir, roleFile) + ": the file can't be read";
    return Made::Failed;
  }
  if (role.status == ReadResult::Status::Missing || adventure.status == ReadResult::Status::Missing) {
    return Made::NoSource;
  }
  const std::string sources = adventure.data + '\0' + role.data;
  auto it = cache_.find(path);
  if (it != cache_.end() && it->second.sources == sources) {
    lastError_.clear();
    bytes = &it->second.package;
    return Made::Ok;
  }
  std::string package;
  ++compilations_;
  // A source over its limit (TooLarge) is the compiler's to report too.
  if (!compilePackageAt(inner_, path, package, lastError_, limits_)) {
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
  e.sources = sources;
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

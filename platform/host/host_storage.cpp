#include "host_storage.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <system_error>
#include <utility>
#include <vector>

namespace tandem::host {

namespace fs = std::filesystem;

namespace {

// Closes a descriptor on every path out of a function.
class Fd {
 public:
  explicit Fd(int fd = -1) : fd_(fd) {}
  ~Fd() { reset(); }
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;
  Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  Fd& operator=(Fd&& other) noexcept {
    if (this != &other) {
      reset();
      fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
  }
  int get() const { return fd_; }
  bool valid() const { return fd_ >= 0; }
  // Hands the descriptor over (to fdopendir).
  int release() { return std::exchange(fd_, -1); }
  // Closes now and reports whether close succeeded (some file systems report
  // a write error only there).
  bool close() { return ::close(std::exchange(fd_, -1)) == 0; }

 private:
  void reset() {
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }
  int fd_;
};

// Splits a relative path into its components. Refuses empty and absolute
// paths, "..", and NUL bytes (which would cut the C string short). Empty and
// "." components are skipped.
bool splitPath(const std::string& path, std::vector<std::string>& parts) {
  parts.clear();
  if (path.empty() || path[0] == '/' || path.find('\0') != std::string::npos) {
    return false;
  }
  std::size_t start = 0;
  while (start <= path.size()) {
    std::size_t end = path.find('/', start);
    if (end == std::string::npos) {
      end = path.size();
    }
    std::string part = path.substr(start, end - start);
    if (part == "..") {
      return false;
    }
    if (!part.empty() && part != ".") {
      parts.push_back(std::move(part));
    }
    start = end + 1;
  }
  return !parts.empty();
}

// Opens the directory holding the last component, walking from the root one
// component at a time with O_NOFOLLOW so that no symlink is followed. With
// `create`, missing directories are made. On failure errno says why.
Fd openParent(const fs::path& root, const std::vector<std::string>& parts, bool create) {
  Fd dir(::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  for (std::size_t i = 0; dir.valid() && i + 1 < parts.size(); ++i) {
    const char* name = parts[i].c_str();
    int next = ::openat(dir.get(), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (next < 0 && errno == ENOENT && create) {
      if (::mkdirat(dir.get(), name, 0777) != 0 && errno != EEXIST) {
        return Fd();
      }
      next = ::openat(dir.get(), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    }
    dir = Fd(next);
  }
  return dir;
}

bool writeAll(int fd, const std::string& data) {
  std::size_t done = 0;
  while (done < data.size()) {
    const ssize_t n = ::write(fd, data.data() + done, data.size() - done);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    done += static_cast<std::size_t>(n);
  }
  return true;
}

// fsync, treating "this file system can't sync this kind of file" as done:
// some file systems refuse fsync on directories.
bool syncFd(int fd) {
  while (::fsync(fd) != 0) {
    if (errno == EINTR) {
      continue;
    }
    return errno == EINVAL || errno == ENOTSUP;
  }
  return true;
}

}  // namespace

HostStorage::HostStorage(fs::path root) : root_(std::move(root)) {}

ReadResult HostStorage::read(const std::string& path, std::size_t maxBytes) {
  ReadResult result;
  std::vector<std::string> parts;
  if (!splitPath(path, parts)) {
    return result;  // Failed: refused
  }
  Fd parent = openParent(root_, parts, false);
  if (!parent.valid()) {
    result.status = errno == ENOENT ? ReadResult::Status::Missing : ReadResult::Status::Failed;
    return result;
  }
  // O_NONBLOCK: opening a FIFO must not hang the game; fstat rejects it below.
  Fd file(::openat(parent.get(), parts.back().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
  if (!file.valid()) {
    result.status = errno == ENOENT ? ReadResult::Status::Missing : ReadResult::Status::Failed;
    return result;
  }
  struct stat st {};
  if (::fstat(file.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
    return result;  // Failed: not a regular file
  }
  const auto size = static_cast<std::uintmax_t>(st.st_size);
  if (size > maxBytes) {
    result.status = ReadResult::Status::TooLarge;
    return result;
  }
  // Read what fstat promised, then probe one more byte: a file that grew in
  // between is refused without reading the rest of it.
  std::string data(static_cast<std::size_t>(size), '\0');
  std::size_t done = 0;
  while (true) {
    char probe = 0;
    const bool full = done >= data.size();
    const ssize_t n = ::read(file.get(), full ? &probe : &data[done], full ? 1 : data.size() - done);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return result;  // Failed
    }
    if (n == 0) {
      break;
    }
    if (full) {
      result.status = ReadResult::Status::TooLarge;
      return result;
    }
    done += static_cast<std::size_t>(n);
  }
  data.resize(done);
  result.status = ReadResult::Status::Ok;
  result.data = std::move(data);
  return result;
}

bool HostStorage::write(const std::string& path, const std::string& data) {
  std::vector<std::string> parts;
  if (!splitPath(path, parts)) {
    return false;
  }
  // The platform chose the root, so it may be created here (a simulated
  // player's first save); everything below it goes through openParent.
  std::error_code ec;
  fs::create_directories(root_, ec);
  Fd parent = openParent(root_, parts, true);
  if (!parent.valid()) {
    return false;
  }
  // O_NOFOLLOW refuses a symlink in the file's place; O_NONBLOCK makes a
  // FIFO without a reader fail instead of hanging.
  Fd file(::openat(parent.get(), parts.back().c_str(),
                   O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0666));
  if (!file.valid()) {
    return false;
  }
  struct stat st {};
  if (::fstat(file.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
    return false;
  }
  // The contract: true only once the data has been handed to the medium, so
  // a later write can't overtake it (ADR-0004). The directory is synced too,
  // for a file that was just created. (On macOS, fsync doesn't flush the
  // drive's own cache; F_FULLFSYNC would. The desktop doesn't need that.)
  return writeAll(file.get(), data) && syncFd(file.get()) && file.close() && syncFd(parent.get());
}

}  // namespace tandem::host

namespace tandem::host {

ListResult HostStorage::listDirectories(const std::string& path, std::size_t maxEntries) {
  ListResult result;
  Fd dir;
  if (path.empty()) {
    dir = Fd(::open(root_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  } else {
    std::vector<std::string> parts;
    if (!splitPath(path, parts)) {
      return result;  // Failed: refused
    }
    Fd parent = openParent(root_, parts, false);
    if (parent.valid()) {
      dir = Fd(::openat(parent.get(), parts.back().c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    }
  }
  if (!dir.valid()) {
    result.status = errno == ENOENT ? ListResult::Status::Missing : ListResult::Status::Failed;
    return result;
  }
  DIR* listing = ::fdopendir(dir.get());
  if (listing == nullptr) {
    return result;
  }
  dir.release();  // closedir closes it now
  struct Closer {
    DIR* d;
    ~Closer() { ::closedir(d); }
  } closer{listing};
  while (true) {
    errno = 0;
    const dirent* entry = ::readdir(listing);
    if (entry == nullptr) {
      if (errno != 0) {
        result.names.clear();
        return result;  // Failed
      }
      break;
    }
    const std::string name = entry->d_name;
    if (name == "." || name == "..") {
      continue;
    }
    // lstat, not d_type: some file systems leave d_type unknown, and a
    // symlink must never count as a directory. An entry that can't be
    // examined fails the listing rather than vanish from it (a hidden twin
    // would free its adventure's id); one removed meanwhile is just gone.
    struct stat st {};
    if (::fstatat(::dirfd(listing), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
      if (errno == ENOENT) {
        continue;
      }
      result.names.clear();
      return result;  // Failed
    }
    if (!S_ISDIR(st.st_mode)) {
      continue;
    }
    if (result.names.size() == maxEntries) {
      result.names.clear();
      result.status = ListResult::Status::TooMany;
      return result;
    }
    result.names.push_back(name);
  }
  result.status = ListResult::Status::Ok;
  return result;
}

}  // namespace tandem::host

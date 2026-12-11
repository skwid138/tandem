#include "sd_storage.hpp"

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sd_paths.hpp"

namespace tandem::cardputer {

namespace {

int openRead(const char* path) { return ::open(path, O_RDONLY); }
int openWrite(const char* path) { return ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0664); }

// Closes the descriptor on every path out of a function.
class Fd {
 public:
  Fd(const FileIo& io, int fd) : io_(io), fd_(fd) {}
  ~Fd() {
    if (fd_ >= 0) {
      io_.close(fd_);
    }
  }
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;
  int get() const { return fd_; }
  // Closes now and reports the result: FatFs syncs again on close.
  bool closeChecked() {
    const int rc = io_.close(fd_);
    fd_ = -1;
    return rc == 0;
  }

 private:
  const FileIo& io_;
  int fd_;
};

}  // namespace

const FileIo& posixFileIo() {
  static const FileIo io{openRead, openWrite, ::read, ::write, ::fsync, ::close, ::fstat, ::mkdir};
  return io;
}

std::optional<std::string> SdStorage::belowMount(const std::string& path) const {
  // Both the root and the path must stay inside their parents: the root is
  // checked like any path, so a bad root refuses everything.
  if (!rootRel_.empty() && !joinSdPath(mount_, rootRel_)) {
    return std::nullopt;
  }
  if (!joinSdPath(root_, path)) {
    return std::nullopt;
  }
  return rootRel_.empty() ? path : rootRel_ + "/" + path;
}

bool SdStorage::refresh() { return card_.remount(); }

ReadResult SdStorage::read(const std::string& path, std::size_t maxBytes) {
  using Status = ReadResult::Status;
  ReadResult result;
  // With nothing mounted at the mount point, ESP-IDF's VFS answers every open
  // with ENOENT (vfs.c, esp_vfs_open), which would read as Missing. A save
  // that can't be reached must be Failed, never "no save": the engine would
  // start the role over and overwrite the slots once the card is back.
  if (!card_.mounted()) {
    return result;
  }
  const auto rel = belowMount(path);
  const auto full = rel ? std::optional<std::string>(mount_ + "/" + *rel) : std::nullopt;
  if (!full) {
    return result;  // Failed: a path outside the root is not "missing"
  }
  Fd fd(io_, io_.openRead(full->c_str()));
  if (fd.get() < 0) {
    // FatFs reports a missing file or directory as ENOENT (vfs_fat.c).
    result.status = errno == ENOENT ? Status::Missing : Status::Failed;
    return result;
  }
  struct stat st {};
  if (io_.fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
    return result;
  }
  const auto size = static_cast<std::size_t>(st.st_size);
  if (size > maxBytes || size > kMaxFileBytes) {
    result.status = Status::TooLarge;
    return result;
  }
  result.data.assign(size, '\0');
  std::size_t done = 0;
  while (done < size) {
    const ssize_t n = io_.read(fd.get(), &result.data[done], size - done);
    if (n <= 0) {
      result.data.clear();  // an error, or the file shrank under us
      return result;
    }
    done += static_cast<std::size_t>(n);
  }
  result.status = Status::Ok;
  return result;
}

bool SdStorage::write(const std::string& path, const std::string& data) {
  if (!card_.mounted()) {
    return false;  // nothing to write to; see read()
  }
  const auto rel = belowMount(path);
  if (!rel) {
    return false;
  }
  const std::string full = mount_ + "/" + *rel;
  // Every directory from just below the mount point down to the file's own,
  // the root included: a freshly prepared card has none of the save tree.
  for (const auto& dir : parentDirectories(mount_, *rel)) {
    if (io_.mkdir(dir.c_str(), 0775) != 0 && errno != EEXIST) {
      return false;
    }
  }
  // O_TRUNC makes FatFs free the old clusters at once (f_open with
  // FA_CREATE_ALWAYS), so from here until close the file may be empty or
  // partial on the card. ADR-0004's two slots exist for exactly that.
  Fd fd(io_, io_.openWrite(full.c_str()));
  if (fd.get() < 0) {
    return false;
  }
  std::size_t done = 0;
  while (done < data.size()) {
    const ssize_t n = io_.write(fd.get(), data.data() + done, data.size() - done);
    if (n <= 0) {
      return false;
    }
    done += static_cast<std::size_t>(n);
  }
  // fsync -> f_sync: writes the cached sector, then the directory entry
  // (size, start cluster), then waits for the card to finish (CTRL_SYNC).
  if (io_.fsync(fd.get()) != 0) {
    return false;
  }
  return fd.closeChecked();
}

}  // namespace tandem::cardputer

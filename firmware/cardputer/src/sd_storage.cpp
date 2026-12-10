#include "sd_storage.hpp"

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sd_paths.hpp"

namespace tandem::cardputer {

namespace {

// Closes the descriptor on every path out of a function.
class Fd {
 public:
  explicit Fd(int fd) : fd_(fd) {}
  ~Fd() {
    if (fd_ >= 0) {
      ::close(fd_);
    }
  }
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;
  int get() const { return fd_; }
  // Closes now and reports the result: FatFs syncs again on close.
  bool closeChecked() {
    const int rc = ::close(fd_);
    fd_ = -1;
    return rc == 0;
  }

 private:
  int fd_;
};

}  // namespace

std::optional<std::string> SdStorage::read(const std::string& path) {
  const auto full = joinSdPath(root_, path);
  if (!full) {
    return std::nullopt;
  }
  Fd fd(::open(full->c_str(), O_RDONLY));
  if (fd.get() < 0) {
    return std::nullopt;
  }
  struct stat st {};
  if (::fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
      static_cast<std::size_t>(st.st_size) > kMaxFileBytes) {
    return std::nullopt;
  }
  std::string data(static_cast<std::size_t>(st.st_size), '\0');
  std::size_t done = 0;
  while (done < data.size()) {
    const ssize_t n = ::read(fd.get(), &data[done], data.size() - done);
    if (n <= 0) {
      return std::nullopt;  // an error, or the file shrank under us
    }
    done += static_cast<std::size_t>(n);
  }
  return data;
}

bool SdStorage::write(const std::string& path, const std::string& data) {
  const auto full = joinSdPath(root_, path);
  if (!full) {
    return false;
  }
  for (const auto& dir : parentDirectories(root_, path)) {
    if (::mkdir(dir.c_str(), 0775) != 0 && errno != EEXIST) {
      return false;
    }
  }
  // O_TRUNC makes FatFs free the old clusters at once (f_open with
  // FA_CREATE_ALWAYS), so from here until close the file may be empty or
  // partial on the card. ADR-0004's two slots exist for exactly that.
  Fd fd(::open(full->c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0664));
  if (fd.get() < 0) {
    return false;
  }
  std::size_t done = 0;
  while (done < data.size()) {
    const ssize_t n = ::write(fd.get(), data.data() + done, data.size() - done);
    if (n <= 0) {
      return false;
    }
    done += static_cast<std::size_t>(n);
  }
  // fsync -> f_sync: writes the cached sector, then the directory entry
  // (size, start cluster), then waits for the card to finish (CTRL_SYNC).
  if (::fsync(fd.get()) != 0) {
    return false;
  }
  return fd.closeChecked();
}

}  // namespace tandem::cardputer

// The virtual card behind the firmware's plain POSIX calls (sd_storage.cpp),
// without touching the firmware source.
//
// On the device, Arduino's SD.begin() registers FatFs with ESP-IDF's VFS at
// "/sd", and every open/stat/mkdir/opendir whose path starts there goes to the
// card. Here the executable defines those same C functions itself: calls from
// the executable's own objects (the firmware among them) bind to these
// definitions at link time, and anything outside the mount point goes on to
// the C library unchanged (dlsym RTLD_NEXT). Under macOS's two-level
// namespace, libraries (SDL, libc++) keep their own bindings. On ELF (Linux)
// the executable exports the definitions a shared library it links refers
// to, so that library's calls come here too: they pass through, because
// their paths aren't under the mount point and their descriptors aren't the
// card's. With glibc, passing stat() on needs glibc 2.33 or newer (checked
// below).
//
// Modelled: ENOENT while nothing is mounted (ESP-IDF's VFS has no handler for
// the prefix, as sd_storage.cpp notes), EIO for a pulled card or a stale mount
// (a card pulled and put back) [I: the exact errno FatFs gives is HW], EIO on
// reading a save while the rest of the card reads, EIO on reading a content
// file mid-load or writing a save, a power cut right after a save's
// truncating open. Content opens are counted by kind (role package, role
// TOML, adventure.toml): the evidence of which role reader ran. Not modelled:
// FAT's limits (8.3 names, case folding is the host's), cluster allocation,
// SPI timeouts (a pull fails at once), timing, wear, controller caches, a cut
// at any other moment of a write.

#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "virtual_board.hpp"

// Before glibc 2.33, stat() was a wrapper around __xstat, linked statically
// (libc_nonshared.a or inline), and libc.so exported no `stat`:
// dlsym(RTLD_NEXT, "stat") would return null, and the first stat of a host
// path would crash.
#if defined(__GLIBC__)
#if !__GLIBC_PREREQ(2, 33)
#error "native_vfs.cpp needs glibc 2.33 or newer (stat must be a C library symbol)"
#endif
#endif

namespace {

using native::board;

template <typename F>
F realFunction(const char* name) {
  static_assert(sizeof(F) == sizeof(void*), "function pointer");
  void* sym = dlsym(RTLD_NEXT, name);
  F f;
  std::memcpy(&f, &sym, sizeof f);
  return f;
}

// File descriptors opened on the card, so a pulled card fails them too.
std::set<int>& cardFds() {
  static std::set<int> fds;
  return fds;
}

// What each open card descriptor is, for the read and write faults: a content
// file (/tandem/adventures/...), a role file among them (a package or a
// role's TOML), or a save (/tandem/saves/...). A fixed table,
// not a container: these run inside the firmware's calls, where the heap
// model counts every allocation, and the figures must stay the firmware's.
enum FdKind : std::uint8_t { kOther = 0, kContent = 1, kSave = 2, kRole = 3 };
constexpr int kMaxFds = 4096;
FdKind fdKinds[kMaxFds] = {};

void setFdKind(int fd, FdKind kind) {
  if (fd >= 0 && fd < kMaxFds) fdKinds[fd] = kind;
}
FdKind fdKind(int fd) { return fd >= 0 && fd < kMaxFds ? fdKinds[fd] : kOther; }

// C strings only: this runs inside the firmware's calls, where the heap model
// counts every allocation (a std::string here would show in its figures).
bool endsWith(const char* s, const char* suffix) {
  const std::size_t n = std::strlen(s);
  const std::size_t m = std::strlen(suffix);
  return n >= m && std::strcmp(s + n - m, suffix) == 0;
}

// Counts a content file's open by kind (virtual_board.hpp, SdCardModel):
// the evidence of which role reader ran.
// With --content-log, each open is also appended there at once (no stdio, no
// allocation: the heap model counts only the firmware's).
void countContentOpen(const char* cardPath) {
  static const char kContent[] = "/tandem/adventures/";
  if (std::strncmp(cardPath, kContent, sizeof kContent - 1) != 0) return;
  const char* kind = nullptr;
  if (endsWith(cardPath, ".tpk")) {
    ++board.sd.packageOpens;
    kind = "pkg";
  } else if (endsWith(cardPath, "/adventure.toml")) {
    ++board.sd.adventureOpens;
    kind = "adv";
  } else if (endsWith(cardPath, ".toml")) {
    ++board.sd.roleTomlOpens;
    kind = "toml";
  } else {
    return;
  }
  if (board.contentLogFd >= 0) {
    char line[320];
    const int n = std::snprintf(line, sizeof line, "%08x %s %s\n", static_cast<unsigned>(board.config.bootId), kind,
                                cardPath);
    if (n > 0) {
      static auto realWrite = realFunction<ssize_t (*)(int, const void*, size_t)>("write");
      realWrite(board.contentLogFd, line, static_cast<std::size_t>(n) < sizeof line ? n : sizeof line - 1);
    }
  }
}

enum class Where { Host, Card, Refused };

// Maps a path under the mount point to the host directory. Sets errno and
// returns Refused when the card can't be reached.
Where resolve(const char* path, std::string& out) {
  const std::string& mp = board.sd.mountPoint;
  const std::size_t n = mp.size();
  if (path == nullptr || std::strncmp(path, mp.c_str(), n) != 0 || (path[n] != '\0' && path[n] != '/')) {
    return Where::Host;
  }
  if (!board.sd.mounted) {
    errno = ENOENT;
    ++board.sd.failedOps;
    return Where::Refused;
  }
  if (!board.sd.present || board.sd.mountGeneration != board.sd.cardGeneration) {
    errno = EIO;
    ++board.sd.failedOps;
    return Where::Refused;
  }
  const std::string rest = path + n;
  // Defence in depth: the firmware's own path rules refuse "..", so one
  // arriving here is a finding, not a path to follow.
  if (rest.find("/../") != std::string::npos || (rest.size() >= 3 && rest.compare(rest.size() - 3, 3, "/..") == 0)) {
    ++board.sd.escapes;
    errno = EINVAL;
    return Where::Refused;
  }
  out = board.sd.hostRoot + rest;
  return Where::Card;
}

bool cardGone() { return !board.sd.present || !board.sd.mounted || board.sd.mountGeneration != board.sd.cardGeneration; }

}  // namespace

extern "C" {

int open(const char* path, int flags, ...) {
  static auto realOpen = realFunction<int (*)(const char*, int, ...)>("open");
  mode_t mode = 0;
  if (flags & O_CREAT) {
    va_list args;
    va_start(args, flags);
    mode = static_cast<mode_t>(va_arg(args, int));
    va_end(args);
  }
  std::string host;
  const Where where = resolve(path, host);
  if (where == Where::Host) return realOpen(path, flags, mode);
  // An attempt counts, refused or not: a reader that tried a role's TOML ran.
  if ((flags & O_ACCMODE) == O_RDONLY) countContentOpen(path + board.sd.mountPoint.size());
  if (where == Where::Refused) return -1;
  ++board.sd.opens;
  const bool save = host.find("/tandem/saves/") != std::string::npos;
  const bool content = host.find("/tandem/adventures/") != std::string::npos;
  if (save && (flags & O_ACCMODE) == O_RDONLY && board.sd.saveReadErrorsLeft > 0) {
    // A save that can't be read while the rest of the card can (a bad
    // sector, a flaky contact). A pulled card can't produce this: choosing a
    // role reads the content first, which fails before any save is read.
    --board.sd.saveReadErrorsLeft;
    ++board.sd.failedOps;
    errno = EIO;
    return -1;
  }
  const bool truncatingSave = save && (flags & O_TRUNC);
  if (truncatingSave) {
    const auto n = static_cast<int>(board.sd.saveOpens++);
    if (board.sd.powerCutOnSaveOpen == n) {
      // FatFs frees the old clusters at f_open(FA_CREATE_ALWAYS); power goes
      // before a byte of the new record is written.
      const int fd = realOpen(host.c_str(), flags, mode);
      if (fd >= 0) close(fd);
      native::powerCut(path);
    }
  }
  const int fd = realOpen(host.c_str(), flags, mode);
  if (fd >= 0) {
    cardFds().insert(fd);
    const bool roleFile = endsWith(path, ".tpk") || (endsWith(path, ".toml") && !endsWith(path, "/adventure.toml"));
    setFdKind(fd, content ? (roleFile ? kRole : kContent) : save ? kSave : kOther);
  }
  return fd;
}

int mkdir(const char* path, mode_t mode) {
  static auto realMkdir = realFunction<int (*)(const char*, mode_t)>("mkdir");
  std::string host;
  switch (resolve(path, host)) {
    case Where::Host: return realMkdir(path, mode);
    case Where::Refused: return -1;
    case Where::Card: return realMkdir(host.c_str(), mode);
  }
  return -1;
}

DIR* opendir(const char* path) {
  static auto realOpendir = realFunction<DIR* (*)(const char*)>("opendir");
  std::string host;
  switch (resolve(path, host)) {
    case Where::Host: return realOpendir(path);
    case Where::Refused: return nullptr;
    case Where::Card: return realOpendir(host.c_str());
  }
  return nullptr;
}

int stat(const char* path, struct stat* st) {
  static auto realStat = realFunction<int (*)(const char*, struct stat*)>("stat");
  std::string host;
  switch (resolve(path, host)) {
    case Where::Host: return realStat(path, st);
    case Where::Refused: return -1;
    case Where::Card: return realStat(host.c_str(), st);
  }
  return -1;
}

ssize_t read(int fd, void* buf, size_t n) {
  static auto realRead = realFunction<ssize_t (*)(int, void*, size_t)>("read");
  if (cardFds().count(fd) && cardGone()) {
    errno = EIO;
    ++board.sd.failedOps;
    return -1;
  }
  if (board.sd.roleReadErrorsLeft > 0 && fdKind(fd) == kRole) {
    --board.sd.roleReadErrorsLeft;
    errno = EIO;
    ++board.sd.failedOps;
    return -1;
  }
  if (board.sd.contentReadErrorsLeft > 0 && (fdKind(fd) == kContent || fdKind(fd) == kRole)) {
    // A content file that opened but can't be read through (a bad sector,
    // a flaky contact mid-load) while the card stays mounted.
    --board.sd.contentReadErrorsLeft;
    errno = EIO;
    ++board.sd.failedOps;
    return -1;
  }
  return realRead(fd, buf, n);
}

ssize_t write(int fd, const void* buf, size_t n) {
  static auto realWrite = realFunction<ssize_t (*)(int, const void*, size_t)>("write");
  if (cardFds().count(fd) && cardGone()) {
    errno = EIO;
    ++board.sd.failedOps;
    return -1;
  }
  if (board.sd.saveWriteErrorsLeft > 0 && fdKind(fd) == kSave) {
    // A save write the card refuses (full, worn, a flaky contact): the
    // truncating open succeeded, so the slot is left empty, as a torn write.
    --board.sd.saveWriteErrorsLeft;
    errno = EIO;
    ++board.sd.failedOps;
    return -1;
  }
  return realWrite(fd, buf, n);
}

int fsync(int fd) {
  static auto realFsync = realFunction<int (*)(int)>("fsync");
  if (cardFds().count(fd) && cardGone()) {
    errno = EIO;
    ++board.sd.failedOps;
    return -1;
  }
  return realFsync(fd);
}

int close(int fd) {
  static auto realClose = realFunction<int (*)(int)>("close");
  const bool onCard = cardFds().erase(fd) > 0;
  setFdKind(fd, kOther);
  const int rc = realClose(fd);
  if (onCard && cardGone()) {
    errno = EIO;
    ++board.sd.failedOps;
    return -1;
  }
  return rc;
}

}  // extern "C"

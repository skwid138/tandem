// SdStorage is plain POSIX, so it runs here against a temporary directory.
// This tests the adapter's logic (paths, limits, error mapping, checked
// writes), not FatFs or an SD card: that needs the device [HW].

#include <doctest.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sd_storage.hpp"

using tandem::cardputer::SdCard;
using tandem::cardputer::SdStorage;
using Status = tandem::ReadResult::Status;

namespace {

// The card both storages share. mounted() is what SdStorage checks before any
// file access; remount() is what refresh() asks for.
struct FakeCard final : SdCard {
  bool isMounted = true;
  bool remountWorks = true;
  int remounts = 0;
  bool mounted() const override { return isMounted; }
  bool remount() override {
    ++remounts;
    isMounted = remountWorks;
    return isMounted;
  }
};

// For the tests that aren't about the card.
FakeCard& mountedCard() {
  static FakeCard card;
  card = FakeCard();
  return card;
}

struct TempDir {
  std::string path;
  TempDir() {
    std::string tmpl = (std::filesystem::temp_directory_path() / "tandem-sd-test-XXXXXX").string();
    const char* dir = ::mkdtemp(tmpl.data());
    REQUIRE(dir != nullptr);
    path = dir;
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

void putFile(const std::string& path, const std::string& data) {
  std::ofstream out(path, std::ios::binary);
  out << data;
}

}  // namespace

TEST_CASE("write creates parent directories and read returns the bytes") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  REQUIRE(s.write("example/slot0/archivist.sav", std::string("abc\0def", 7)));
  const auto r = s.read("example/slot0/archivist.sav", 100);
  CHECK(r.status == Status::Ok);
  CHECK(r.data == std::string("abc\0def", 7));
  // The directories exist now; the next save into them must still work.
  REQUIRE(s.write("example/slot1/archivist.sav", "second"));
  CHECK(s.read("example/slot1/archivist.sav", 100).data == "second");
}

TEST_CASE("write creates the root and every directory below the mount point") {
  // A card prepared per the validation plan has /tandem/adventures/... but
  // no /tandem/saves: the first save must create it (review 2, C1).
  TempDir tmp;
  REQUIRE(::mkdir((tmp.path + "/tandem").c_str(), 0755) == 0);
  REQUIRE(::mkdir((tmp.path + "/tandem/adventures").c_str(), 0755) == 0);
  SdStorage saves(mountedCard(), tmp.path, "tandem/saves");
  REQUIRE(saves.write("example/slot0/archivist.sav", "x"));
  CHECK(saves.read("example/slot0/archivist.sav", 10).data == "x");
  struct stat st {};
  CHECK(::stat((tmp.path + "/tandem/saves/example/slot0/archivist.sav").c_str(), &st) == 0);

  SdStorage diag(mountedCard(), tmp.path, "tandem/saves/_diag");
  CHECK(diag.write("slot1/selftest.sav", "y"));
  CHECK(diag.read("slot1/selftest.sav", 10).data == "y");
}

TEST_CASE("an empty card gets the whole tree on the first write") {
  TempDir tmp;
  SdStorage saves(mountedCard(), tmp.path, "tandem/saves");
  CHECK(saves.read("example/slot0/archivist.sav", 10).status == Status::Missing);
  REQUIRE(saves.write("example/slot0/archivist.sav", "z"));
  CHECK(saves.read("example/slot0/archivist.sav", 10).data == "z");
}

TEST_CASE("a root that would leave the mount point is refused") {
  TempDir tmp;
  for (const char* bad : {"../x", "/abs", "a/../b", "a\\b"}) {
    SdStorage s(mountedCard(), tmp.path, bad);
    CHECK(s.read("f", 10).status == Status::Failed);
    CHECK_FALSE(s.write("f", "x"));
  }
}

TEST_CASE("write replaces a longer file completely") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  REQUIRE(s.write("a.sav", std::string(5000, 'x')));
  REQUIRE(s.write("a.sav", "short"));
  CHECK(s.read("a.sav", 10000).data == "short");
}

TEST_CASE("an empty file reads as Ok and empty") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  REQUIRE(s.write("empty", ""));
  const auto r = s.read("empty", 10);
  CHECK(r.status == Status::Ok);
  CHECK(r.data.empty());
}

TEST_CASE("a missing file is Missing, not Failed") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  CHECK(s.read("nope.toml", 10).status == Status::Missing);
  CHECK(s.read("no/such/dir/x.toml", 10).status == Status::Missing);
}

TEST_CASE("a file that can't be opened is Failed, not Missing") {
  if (::geteuid() == 0) {
    return;  // root ignores permissions
  }
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  putFile(tmp.path + "/locked.toml", "x");
  REQUIRE(::chmod((tmp.path + "/locked.toml").c_str(), 0) == 0);
  CHECK(s.read("locked.toml", 100).status == Status::Failed);
  (void)::chmod((tmp.path + "/locked.toml").c_str(), 0644);
}

TEST_CASE("a file over the limit is TooLarge and nothing is returned") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  putFile(tmp.path + "/big.toml", std::string(101, 'x'));
  const auto r = s.read("big.toml", 100);
  CHECK(r.status == Status::TooLarge);
  CHECK(r.data.empty());
  CHECK(s.read("big.toml", 101).status == Status::Ok);
}

TEST_CASE("the adapter's own ceiling applies whatever the caller asks") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  putFile(tmp.path + "/huge.toml", std::string(SdStorage::kMaxFileBytes + 1, 'x'));
  CHECK(s.read("huge.toml", SdStorage::kMaxFileBytes * 2).status == Status::TooLarge);
  CHECK(s.read("huge.toml", static_cast<std::size_t>(-1)).status == Status::TooLarge);
}

TEST_CASE("a directory is not a file") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  REQUIRE(::mkdir((tmp.path + "/dir").c_str(), 0755) == 0);
  CHECK(s.read("dir", 100).status == Status::Failed);
  CHECK_FALSE(s.write("dir", "x"));
}

TEST_CASE("paths outside the root are refused for reads and writes") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "root");
  REQUIRE(::mkdir((tmp.path + "/root").c_str(), 0755) == 0);
  putFile(tmp.path + "/secret", "s");
  CHECK(s.read("../secret", 100).status == Status::Failed);
  CHECK(s.read(tmp.path + "/secret", 100).status == Status::Failed);
  CHECK_FALSE(s.write("../escaped", "x"));
  struct stat st {};
  CHECK(::stat((tmp.path + "/escaped").c_str(), &st) != 0);
}

TEST_CASE("write fails when a parent is a file") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  putFile(tmp.path + "/saves", "not a directory");
  CHECK_FALSE(s.write("saves/example/a.sav", "x"));
}

TEST_CASE("write fails when the directory is read-only") {
  if (::geteuid() == 0) {
    return;  // root ignores permissions
  }
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "");
  REQUIRE(::mkdir((tmp.path + "/ro").c_str(), 0555) == 0);
  CHECK_FALSE(s.write("ro/a.sav", "x"));
  (void)::chmod((tmp.path + "/ro").c_str(), 0755);
}

// Fault injection through the FileIo seam: each step of a read or a write can
// fail, and the storage must report the failure, never success.
namespace faults {

int failAfterBytes = -1;  // write(): accept this many bytes in total, then fail
int maxPerCall = -1;      // write(): accept at most this many bytes per call
bool writeReturnsZero = false;
bool fsyncFails = false;
bool closeFails = false;
bool readFails = false;
bool readShort = false;  // read(): report end of file early

int written = 0;

void reset() {
  failAfterBytes = -1;
  maxPerCall = -1;
  writeReturnsZero = false;
  fsyncFails = closeFails = readFails = readShort = false;
  written = 0;
}

ssize_t write(int fd, const void* buf, size_t n) {
  if (writeReturnsZero) return 0;
  if (maxPerCall >= 0 && static_cast<size_t>(maxPerCall) < n) n = static_cast<size_t>(maxPerCall);
  if (failAfterBytes >= 0) {
    const int left = failAfterBytes - written;
    if (left <= 0) {
      errno = EIO;
      return -1;
    }
    if (static_cast<size_t>(left) < n) n = static_cast<size_t>(left);  // a short write
  }
  const ssize_t r = ::write(fd, buf, n);
  if (r > 0) written += static_cast<int>(r);
  return r;
}
int fsync(int fd) {
  if (fsyncFails) {
    errno = EIO;
    return -1;
  }
  return ::fsync(fd);
}
int close(int fd) {
  const int r = ::close(fd);
  if (closeFails) {
    errno = EIO;
    return -1;
  }
  return r;
}
ssize_t read(int fd, void* buf, size_t n) {
  if (readFails) {
    errno = EIO;
    return -1;
  }
  if (readShort) return 0;
  return ::read(fd, buf, n);
}

const tandem::cardputer::FileIo& io() {
  static tandem::cardputer::FileIo f = [] {
    tandem::cardputer::FileIo copy = tandem::cardputer::posixFileIo();
    copy.write = faults::write;
    copy.fsync = faults::fsync;
    copy.close = faults::close;
    copy.read = faults::read;
    return copy;
  }();
  return f;
}

}  // namespace faults

TEST_CASE("short writes are completed") {
  TempDir tmp;
  faults::reset();
  SdStorage s(mountedCard(), tmp.path, "", faults::io());
  faults::maxPerCall = 100;
  REQUIRE(s.write("a.sav", std::string(3000, 'q')));
  CHECK(faults::written == 3000);
  faults::reset();
  CHECK(s.read("a.sav", 5000).data == std::string(3000, 'q'));
}

TEST_CASE("a failed write is reported, also after a partial one") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "", faults::io());
  for (int after : {0, 1, 100}) {
    faults::reset();
    faults::failAfterBytes = after;
    CHECK_FALSE(s.write("a.sav", std::string(500, 'q')));
  }
  faults::reset();
  faults::writeReturnsZero = true;  // must not loop forever
  CHECK_FALSE(s.write("a.sav", "data"));
  faults::reset();
}

TEST_CASE("a failed fsync is reported") {
  TempDir tmp;
  faults::reset();
  faults::fsyncFails = true;
  SdStorage s(mountedCard(), tmp.path, "", faults::io());
  CHECK_FALSE(s.write("a.sav", "data"));
  faults::reset();
}

TEST_CASE("a failed close is reported") {
  TempDir tmp;
  faults::reset();
  faults::closeFails = true;
  SdStorage s(mountedCard(), tmp.path, "", faults::io());
  CHECK_FALSE(s.write("a.sav", "data"));
  faults::reset();
}

TEST_CASE("a failed or short read is Failed and returns no data") {
  TempDir tmp;
  faults::reset();
  SdStorage s(mountedCard(), tmp.path, "", faults::io());
  REQUIRE(s.write("a.toml", "some content"));
  faults::readFails = true;
  auto r = s.read("a.toml", 100);
  CHECK(r.status == Status::Failed);
  CHECK(r.data.empty());
  faults::reset();
  faults::readShort = true;
  r = s.read("a.toml", 100);
  CHECK(r.status == Status::Failed);
  CHECK(r.data.empty());
  faults::reset();
}

// ---- the shared card: refresh() and an unmounted card ----------------------
//
// The engine calls refresh() on the content storage and then on the saves
// storage when the player presses Enter on its error screen, and on the saves
// storage once before the next save after a failed one (tandem/storage.hpp).

namespace calls {

// Every FileIo call SdStorage makes, counted, then done for real.
int count = 0;
int openRead(const char* p) { ++count; return tandem::cardputer::posixFileIo().openRead(p); }
int openWrite(const char* p) { ++count; return tandem::cardputer::posixFileIo().openWrite(p); }
ssize_t read(int fd, void* b, size_t n) { ++count; return ::read(fd, b, n); }
ssize_t write(int fd, const void* b, size_t n) { ++count; return ::write(fd, b, n); }
int fsync(int fd) { ++count; return ::fsync(fd); }
int close(int fd) { ++count; return ::close(fd); }
int fstat(int fd, struct stat* st) { ++count; return ::fstat(fd, st); }
int mkdir(const char* p, mode_t m) { ++count; return ::mkdir(p, m); }
int opened = 0;  // directories opened and not closed
int readdirs = 0;
DIR* openDir(const char* p) {
  ++count;
  DIR* d = ::opendir(p);
  if (d != nullptr) ++opened;
  return d;
}
struct dirent* readDir(DIR* d) { ++count; ++readdirs; return ::readdir(d); }
int closeDir(DIR* d) { ++count; --opened; return ::closedir(d); }
int stat(const char* p, struct stat* st) { ++count; return ::stat(p, st); }

const tandem::cardputer::FileIo& io() {
  static const tandem::cardputer::FileIo f{openRead, openWrite, read, write, fsync, close, fstat, mkdir,
                                           openDir, readDir, closeDir, stat};
  return f;
}

// openRead() fails with this errno, without touching the file system.
int openErrno = 0;
int failOpen(const char*) {
  errno = openErrno;
  return -1;
}
const tandem::cardputer::FileIo& failingOpen() {
  static tandem::cardputer::FileIo f = [] {
    tandem::cardputer::FileIo copy = tandem::cardputer::posixFileIo();
    copy.openRead = failOpen;
    return copy;
  }();
  return f;
}

}  // namespace calls

TEST_CASE("refresh remounts the card and says whether it is back") {
  TempDir tmp;
  FakeCard card;
  SdStorage s(card, tmp.path, "tandem/saves");
  CHECK(s.refresh());
  CHECK(card.remounts == 1);
  card.remountWorks = false;
  CHECK_FALSE(s.refresh());
  CHECK(card.remounts == 2);
}

TEST_CASE("content and saves share one card") {
  TempDir tmp;
  FakeCard card;
  SdStorage content(card, tmp.path, "tandem/adventures");
  SdStorage saves(card, tmp.path, "tandem/saves");
  std::filesystem::create_directories(tmp.path + "/tandem/adventures");
  putFile(tmp.path + "/tandem/adventures/a.toml", "a");
  card.remountWorks = false;
  CHECK_FALSE(saves.refresh());  // a failed remount through the saves...
  CHECK(content.read("a.toml", 10).status == Status::Failed);  // ...is seen by the content
  card.remountWorks = true;
  CHECK(content.refresh());
  CHECK(card.remounts == 2);
  CHECK(content.read("a.toml", 10).ok());
  // Review 3, E6: after a failed save the engine refreshes only the saves
  // storage; the content, on the same card, reads on without its own.
  CHECK(saves.refresh());
  CHECK(card.remounts == 3);
  CHECK(content.read("a.toml", 10).ok());
}

TEST_CASE("refresh never touches a file, whether the card comes back or not") {
  TempDir tmp;
  FakeCard card;
  SdStorage s(card, tmp.path, "tandem/saves", calls::io());
  calls::count = 0;
  CHECK(s.refresh());
  card.remountWorks = false;
  CHECK_FALSE(s.refresh());
  CHECK(calls::count == 0);
  CHECK(std::filesystem::is_empty(tmp.path));
}

TEST_CASE("while the card isn't mounted, reads are Failed, never Missing, and writes do nothing") {
  // With nothing mounted at /sd, ESP-IDF's VFS answers every open with ENOENT
  // (vfs.c, esp_vfs_open), which would read as Missing: a save that can't be
  // reached must never look like no save at all.
  TempDir tmp;
  FakeCard card;
  SdStorage s(card, tmp.path, "", calls::io());
  putFile(tmp.path + "/there.sav", "data");
  card.isMounted = false;
  calls::count = 0;
  CHECK(s.read("there.sav", 100).status == Status::Failed);
  CHECK(s.read("nowhere.sav", 100).status == Status::Failed);
  CHECK_FALSE(s.write("new/slot0/a.sav", "x"));
  CHECK_FALSE(s.write("there.sav", "overwritten"));
  CHECK(calls::count == 0);
  CHECK_FALSE(std::filesystem::exists(tmp.path + "/new"));
  card.isMounted = true;
  const auto back = s.read("there.sav", 100);
  REQUIRE(back.ok());
  CHECK(back.data == "data");
}

TEST_CASE("only ENOENT is Missing; every other open error is Failed") {
  TempDir tmp;
  SdStorage s(mountedCard(), tmp.path, "", calls::failingOpen());
  calls::openErrno = ENOENT;
  CHECK(s.read("a.sav", 10).status == Status::Missing);
  // What a stale or pulled card can give back through FatFs (vfs_fat.c maps
  // FR_DISK_ERR to EIO, FR_NOT_READY to ENODEV), and a few more.
  for (const int e : {EIO, ENODEV, ENXIO, EACCES, EBADF, EINVAL, ENOTDIR, EBUSY, 0}) {
    CAPTURE(e);
    calls::openErrno = e;
    CHECK(s.read("a.sav", 10).status == Status::Failed);
  }
}

// ---- listDirectories: the adventure library (#2) ---------------------------

using ListStatus = tandem::ListResult::Status;

namespace {

std::vector<std::string> sortedNames(std::vector<std::string> names) {
  std::sort(names.begin(), names.end());
  return names;
}

}  // namespace

namespace listfaults {

// readdir() fails with EIO after this many entries (-1: never).
int failAfter = -1;
int seen = 0;
// opendir() fails with this errno (0: never).
int openErrno = 0;
// stat() fails with EIO for a name ending in this (empty: never).
std::string statFailsFor;

void reset() {
  failAfter = -1;
  seen = 0;
  openErrno = 0;
  statFailsFor.clear();
  calls::opened = 0;
  calls::readdirs = 0;
}

DIR* openDir(const char* p) {
  if (openErrno != 0) {
    errno = openErrno;
    return nullptr;
  }
  return calls::openDir(p);
}
struct dirent* readDir(DIR* d) {
  if (failAfter >= 0 && seen++ >= failAfter) {
    ++calls::readdirs;
    errno = EIO;
    return nullptr;
  }
  return calls::readDir(d);
}
int stat(const char* p, struct stat* st) {
  const std::string path = p;
  if (!statFailsFor.empty() && path.size() >= statFailsFor.size() &&
      path.compare(path.size() - statFailsFor.size(), statFailsFor.size(), statFailsFor) == 0) {
    errno = EIO;
    return -1;
  }
  return calls::stat(p, st);
}

const tandem::cardputer::FileIo& io() {
  static tandem::cardputer::FileIo f = [] {
    tandem::cardputer::FileIo copy = calls::io();
    copy.openDir = openDir;
    copy.readDir = readDir;
    copy.stat = stat;
    return copy;
  }();
  return f;
}

}  // namespace listfaults

TEST_CASE("listDirectories names the directories in the root, never files, '.' or '..'") {
  TempDir tmp;
  std::filesystem::create_directories(tmp.path + "/tandem/adventures/example");
  std::filesystem::create_directories(tmp.path + "/tandem/adventures/lighthouse/sub");
  std::filesystem::create_directories(tmp.path + "/tandem/adventures/.hidden");
  putFile(tmp.path + "/tandem/adventures/notes.txt", "a file, not an adventure");
  putFile(tmp.path + "/tandem/adventures/._example", "macOS metadata");
  listfaults::reset();
  SdStorage s(mountedCard(), tmp.path, "tandem/adventures", listfaults::io());
  const auto root = s.listDirectories("", 16);
  REQUIRE(root.ok());
  // Hidden names are listed: the engine skips them.
  CHECK(sortedNames(root.names) == std::vector<std::string>{".hidden", "example", "lighthouse"});
  const auto inside = s.listDirectories("lighthouse", 16);
  REQUIRE(inside.ok());
  CHECK(inside.names == std::vector<std::string>{"sub"});
  CHECK(calls::opened == 0);  // every directory opened was closed
}

TEST_CASE("listDirectories: a missing directory is Missing; a file or a bad path is Failed") {
  TempDir tmp;
  putFile(tmp.path + "/file.txt", "x");
  listfaults::reset();
  SdStorage s(mountedCard(), tmp.path, "", listfaults::io());
  CHECK(s.listDirectories("nowhere", 16).status == ListStatus::Missing);
  CHECK(s.listDirectories("file.txt", 16).status == ListStatus::Failed);
  calls::count = 0;
  for (const char* bad : {"../", "..", "/tmp", "a/../b", "./a", "a\\b"}) {
    CAPTURE(bad);
    CHECK(s.listDirectories(bad, 16).status == ListStatus::Failed);
  }
  CHECK(calls::count == 0);  // refused before any file call
  SdStorage gone(mountedCard(), tmp.path, "no/such/root", listfaults::io());
  CHECK(gone.listDirectories("", 16).status == ListStatus::Missing);
  SdStorage escaping(mountedCard(), tmp.path, "../x", listfaults::io());
  CHECK(escaping.listDirectories("", 16).status == ListStatus::Failed);
}

TEST_CASE("listDirectories: more than the limit is TooMany with no names, and reading stops there") {
  TempDir tmp;
  for (int i = 0; i < 10; ++i) {
    std::filesystem::create_directories(tmp.path + "/d" + std::to_string(i));
  }
  listfaults::reset();
  SdStorage s(mountedCard(), tmp.path, "", listfaults::io());
  const auto all = s.listDirectories("", 10);
  REQUIRE(all.ok());
  CHECK(all.names.size() == 10);
  calls::readdirs = 0;
  const auto tooMany = s.listDirectories("", 3);
  CHECK(tooMany.status == ListStatus::TooMany);
  CHECK(tooMany.names.empty());
  // "." and ".." may come first on the host; FatFs lists neither.
  CHECK(calls::readdirs <= 6);
  CHECK(calls::opened == 0);
}

TEST_CASE("listDirectories while the card isn't mounted is Failed, without touching anything") {
  TempDir tmp;
  std::filesystem::create_directories(tmp.path + "/a");
  FakeCard card;
  card.isMounted = false;
  listfaults::reset();
  SdStorage s(card, tmp.path, "", listfaults::io());
  calls::count = 0;
  const auto r = s.listDirectories("", 16);
  CHECK(r.status == ListStatus::Failed);
  CHECK(r.names.empty());
  CHECK(calls::count == 0);
}

TEST_CASE("listDirectories: any error while listing is Failed, with no names") {
  TempDir tmp;
  for (const char* d : {"a", "b", "c"}) {
    std::filesystem::create_directories(tmp.path + "/" + d);
  }
  SdStorage s(mountedCard(), tmp.path, "", listfaults::io());

  listfaults::reset();
  // A read error once at least one directory has been collected (the host
  // lists "." and ".." first; FatFs lists neither): no partial list.
  listfaults::failAfter = 3;
  auto r = s.listDirectories("", 16);
  CHECK(r.status == ListStatus::Failed);
  CHECK(r.names.empty());
  CHECK(calls::opened == 0);

  listfaults::reset();
  listfaults::statFailsFor = "/b";  // one entry can't be examined
  r = s.listDirectories("", 16);
  CHECK(r.status == ListStatus::Failed);
  CHECK(r.names.empty());
  CHECK(calls::opened == 0);

  for (const int e : {EIO, ENODEV, EACCES, ENOTDIR}) {
    CAPTURE(e);
    listfaults::reset();
    listfaults::openErrno = e;
    CHECK(s.listDirectories("", 16).status == ListStatus::Failed);
  }
  listfaults::reset();
  listfaults::openErrno = ENOENT;
  CHECK(s.listDirectories("", 16).status == ListStatus::Missing);
}

TEST_CASE("listDirectories: exactly the limit is Ok, one more is TooMany") {
  TempDir tmp;
  for (int i = 0; i < 4; ++i) {
    std::filesystem::create_directories(tmp.path + "/d" + std::to_string(i));
  }
  putFile(tmp.path + "/a-file", "files don't count");
  listfaults::reset();
  SdStorage s(mountedCard(), tmp.path, "", listfaults::io());
  CHECK(s.listDirectories("", 4).ok());
  CHECK(s.listDirectories("", 4).names.size() == 4);
  const auto over = s.listDirectories("", 3);
  CHECK(over.status == ListStatus::TooMany);
  CHECK(over.names.empty());
}

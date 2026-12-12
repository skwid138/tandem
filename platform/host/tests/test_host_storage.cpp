#include <doctest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "host_storage.hpp"

namespace fs = std::filesystem;
using tandem::ReadResult;
using tandem::host::HostStorage;
using Status = tandem::ReadResult::Status;

namespace {
// A fresh directory per test under the system temp dir, removed afterwards.
struct TempDir {
  fs::path path;
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("tandem-host-test-" + std::to_string(stamp));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void put(const fs::path& p, const std::string& data) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << data;
}

std::string get(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

constexpr std::size_t kBig = 1 << 20;
}  // namespace

TEST_CASE("a written file reads back byte for byte, binary included") {
  TempDir dir;
  HostStorage storage(dir.path);
  const std::string data("line one\nline two\0with a NUL\r\n", 30);
  // A save slot's path, relative to the saves root (ADR-0004).
  REQUIRE(storage.write("example/slot0/archivist.sav", data));
  const ReadResult back = storage.read("example/slot0/archivist.sav", kBig);
  REQUIRE(back.ok());
  CHECK(back.data == data);
}

TEST_CASE("write replaces the whole file, including a longer old one") {
  TempDir dir;
  HostStorage storage(dir.path);
  REQUIRE(storage.write("f.txt", "a much longer original content"));
  REQUIRE(storage.write("f.txt", "short"));
  CHECK(storage.read("f.txt", kBig).data == "short");
}

TEST_CASE("write creates a missing root and its directories") {
  TempDir dir;
  HostStorage storage(dir.path / "players" / "one");
  REQUIRE(storage.write("example/slot0/archivist.sav", "x"));
  CHECK(get(dir.path / "players" / "one" / "example" / "slot0" / "archivist.sav") == "x");
}

TEST_CASE("a missing file is Missing; a directory or other non-file is Failed") {
  TempDir dir;
  fs::create_directories(dir.path / "sub");
  HostStorage storage(dir.path);
  CHECK(storage.read("nope.toml", kBig).status == Status::Missing);
  CHECK(storage.read("missing/dir/nope.toml", kBig).status == Status::Missing);
  CHECK(storage.read("sub", kBig).status == Status::Failed);
  REQUIRE(::mkfifo((dir.path / "fifo").c_str(), 0600) == 0);
  CHECK(storage.read("fifo", kBig).status == Status::Failed);  // and doesn't hang
  CHECK_FALSE(storage.write("fifo", "x"));                      // nor here
}

TEST_CASE("the size limit is checked before reading") {
  TempDir dir;
  put(dir.path / "f.toml", std::string(100, 'x'));
  HostStorage storage(dir.path);
  const ReadResult exact = storage.read("f.toml", 100);
  CHECK(exact.ok());
  CHECK(exact.data.size() == 100);
  const ReadResult over = storage.read("f.toml", 99);
  CHECK(over.status == Status::TooLarge);
  CHECK(over.data.empty());
  CHECK(storage.read("f.toml", 0).status == Status::TooLarge);
  put(dir.path / "empty.toml", "");
  CHECK(storage.read("empty.toml", 0).ok());
}

TEST_CASE("paths that escape the root are refused") {
  TempDir dir;
  fs::create_directories(dir.path / "root");
  HostStorage storage(dir.path / "root");
  CHECK_FALSE(storage.write("../escaped.txt", "x"));
  CHECK_FALSE(fs::exists(dir.path / "escaped.txt"));
  CHECK_FALSE(storage.write("a/../../escaped.txt", "x"));
  CHECK_FALSE(storage.write((dir.path / "abs.txt").string(), "x"));
  CHECK_FALSE(fs::exists(dir.path / "abs.txt"));
  CHECK_FALSE(storage.write("", "x"));
  CHECK_FALSE(storage.write(std::string("a\0b", 3), "x"));
  CHECK(storage.read("../root/x", kBig).status == Status::Failed);
  CHECK(storage.read(std::string("x\0y", 3), kBig).status == Status::Failed);
}

TEST_CASE("symlinks below the root are never followed") {
  TempDir dir;
  put(dir.path / "outside" / "secret.txt", "secret");
  fs::create_directories(dir.path / "root" / "real");
  put(dir.path / "root" / "real" / "file.txt", "inside");
  fs::create_symlink(dir.path / "outside" / "secret.txt", dir.path / "root" / "link.txt");
  fs::create_directory_symlink(dir.path / "outside", dir.path / "root" / "linkdir");
  fs::create_directory_symlink(dir.path / "root" / "real", dir.path / "root" / "inner");
  HostStorage storage(dir.path / "root");

  CHECK(storage.read("real/file.txt", kBig).data == "inside");
  // A symlinked file, a symlinked directory pointing out, and even one
  // pointing inside the root: all refused.
  CHECK(storage.read("link.txt", kBig).status == Status::Failed);
  CHECK(storage.read("linkdir/secret.txt", kBig).status == Status::Failed);
  CHECK(storage.read("inner/file.txt", kBig).status == Status::Failed);
  CHECK_FALSE(storage.write("link.txt", "overwritten"));
  CHECK_FALSE(storage.write("linkdir/secret.txt", "overwritten"));
  CHECK_FALSE(storage.write("linkdir/new.txt", "x"));
  CHECK(get(dir.path / "outside" / "secret.txt") == "secret");
  CHECK_FALSE(fs::exists(dir.path / "outside" / "new.txt"));
}

TEST_CASE("the root itself may be a symlink: the platform chose it") {
  TempDir dir;
  fs::create_directories(dir.path / "real");
  fs::create_directory_symlink(dir.path / "real", dir.path / "root");
  HostStorage storage(dir.path / "root");
  REQUIRE(storage.write("a.txt", "x"));
  CHECK(storage.read("a.txt", kBig).data == "x");
}

TEST_CASE("a file that can't be written reports failure") {
  TempDir dir;
  fs::create_directories(dir.path / "locked");
  HostStorage storage(dir.path);
  REQUIRE(::chmod((dir.path / "locked").c_str(), 0500) == 0);
  if (::geteuid() != 0) {  // root ignores permissions
    CHECK_FALSE(storage.write("locked/a.txt", "x"));
  }
  ::chmod((dir.path / "locked").c_str(), 0700);
}

// ---- listing directories (the adventure library) ---------------------------

namespace {
std::vector<std::string> sorted(std::vector<std::string> v) {
  std::sort(v.begin(), v.end());
  return v;
}
using ListStatus = tandem::ListResult::Status;
}  // namespace

TEST_CASE("listDirectories names the directories inside a path, never files, '.' or '..'") {
  TempDir dir;
  HostStorage storage(dir.path);
  put(dir.path / "example" / "adventure.toml", "x");
  put(dir.path / "lighthouse" / "adventure.toml", "x");
  fs::create_directories(dir.path / ".hidden");
  fs::create_directories(dir.path / "empty");
  put(dir.path / "notes.txt", "a file, not an adventure");
  put(dir.path / "example" / "sub" / "deep.toml", "x");

  const tandem::ListResult root = storage.listDirectories("", 16);
  REQUIRE(root.ok());
  // Hidden names are listed: skipping them is the caller's choice.
  CHECK(sorted(root.names) == std::vector<std::string>{".hidden", "empty", "example", "lighthouse"});

  const tandem::ListResult inside = storage.listDirectories("example", 16);
  REQUIRE(inside.ok());
  CHECK(inside.names == std::vector<std::string>{"sub"});
}

TEST_CASE("listDirectories: missing, too many, not a directory, outside the root") {
  TempDir dir;
  HostStorage storage(dir.path);
  for (int i = 0; i < 5; ++i) {
    fs::create_directories(dir.path / ("d" + std::to_string(i)));
  }
  put(dir.path / "file.txt", "x");
  CHECK(storage.listDirectories("nowhere", 16).status == ListStatus::Missing);
  CHECK(storage.listDirectories("", 5).ok());
  const tandem::ListResult tooMany = storage.listDirectories("", 4);
  CHECK(tooMany.status == ListStatus::TooMany);
  CHECK(tooMany.names.empty());
  CHECK(storage.listDirectories("file.txt", 16).status == ListStatus::Failed);
  CHECK(storage.listDirectories("../", 16).status == ListStatus::Failed);
  CHECK(storage.listDirectories("/tmp", 16).status == ListStatus::Failed);
  HostStorage gone(dir.path / "no-root");
  CHECK(gone.listDirectories("", 16).status == ListStatus::Missing);
}

TEST_CASE("listDirectories never follows a symlink, to a directory or along the path") {
  TempDir dir;
  TempDir outside;
  fs::create_directories(outside.path / "secret");
  fs::create_directories(dir.path / "real");
  fs::create_directory_symlink(outside.path, dir.path / "link");
  HostStorage storage(dir.path);
  const tandem::ListResult root = storage.listDirectories("", 16);
  REQUIRE(root.ok());
  CHECK(root.names == std::vector<std::string>{"real"});
  CHECK(storage.listDirectories("link", 16).status == ListStatus::Failed);
}

TEST_CASE("a Storage that can't list says Failed, so existing backends need no change") {
  struct ReadOnly : tandem::Storage {
    ReadResult read(const std::string&, std::size_t) override { return ReadResult{}; }
    bool write(const std::string&, const std::string&) override { return false; }
  } plain;
  CHECK(plain.listDirectories("", 16).status == ListStatus::Failed);
}

TEST_CASE("listDirectories fails when an entry can't be examined, rather than leave it out") {
  TempDir dir;
  // Readable but not searchable: the names list, but none can be examined.
  fs::create_directories(dir.path / "locked" / "twin");
  ::chmod((dir.path / "locked").c_str(), 0444);
  HostStorage storage(dir.path);
  const tandem::ListResult r = storage.listDirectories("locked", 16);
  ::chmod((dir.path / "locked").c_str(), 0755);
  if (::geteuid() == 0) {
    return;  // root examines anything: nothing to test
  }
  CHECK(r.status == ListStatus::Failed);
  CHECK(r.names.empty());
}

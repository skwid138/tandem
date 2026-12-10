#include <doctest.h>

#include <chrono>
#include <filesystem>
#include <string>

#include "host_storage.hpp"

namespace fs = std::filesystem;
using tandem::host::HostStorage;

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
}  // namespace

TEST_CASE("a written file reads back byte for byte, binary included") {
  TempDir dir;
  HostStorage storage(dir.path);
  const std::string data("line one\nline two\0with a NUL\r\n", 30);
  REQUIRE(storage.write("saves/example/a.sav", data));
  const auto back = storage.read("saves/example/a.sav");
  REQUIRE(back.has_value());
  CHECK(*back == data);
}

TEST_CASE("write replaces the whole file, including a longer old one") {
  TempDir dir;
  HostStorage storage(dir.path);
  REQUIRE(storage.write("f.txt", "a much longer original content"));
  REQUIRE(storage.write("f.txt", "short"));
  CHECK(storage.read("f.txt").value() == "short");
}

TEST_CASE("a missing file reads as nullopt") {
  TempDir dir;
  HostStorage storage(dir.path);
  CHECK_FALSE(storage.read("nope.toml").has_value());
  CHECK_FALSE(storage.read("missing/dir/nope.toml").has_value());
}

TEST_CASE("a directory is not a readable file") {
  TempDir dir;
  fs::create_directories(dir.path / "sub");
  HostStorage storage(dir.path);
  CHECK_FALSE(storage.read("sub").has_value());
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
  CHECK_FALSE(storage.read("../root/x").has_value());
}

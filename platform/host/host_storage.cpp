#include "host_storage.hpp"

#include <fstream>
#include <iterator>
#include <system_error>

namespace tandem::host {

namespace fs = std::filesystem;

HostStorage::HostStorage(fs::path root) : root_(std::move(root)) {}

std::optional<fs::path> HostStorage::resolve(const std::string& path) const {
  const fs::path relative(path);
  if (path.empty() || relative.is_absolute() || relative.has_root_name()) {
    return std::nullopt;
  }
  for (const auto& part : relative) {
    if (part == "..") {
      return std::nullopt;
    }
  }
  return root_ / relative;
}

std::optional<std::string> HostStorage::read(const std::string& path) {
  const auto full = resolve(path);
  if (!full) {
    return std::nullopt;
  }
  std::error_code ec;
  if (!fs::is_regular_file(*full, ec)) {
    return std::nullopt;
  }
  std::ifstream in(*full, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (in.bad()) {
    return std::nullopt;
  }
  return data;
}

bool HostStorage::write(const std::string& path, const std::string& data) {
  const auto full = resolve(path);
  if (!full) {
    return false;
  }
  std::error_code ec;
  fs::create_directories(full->parent_path(), ec);
  if (ec) {
    return false;
  }
  std::ofstream out(*full, std::ios::binary | std::ios::trunc);
  if (!out) {
    return false;
  }
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.flush();
  return static_cast<bool>(out);
}

}  // namespace tandem::host

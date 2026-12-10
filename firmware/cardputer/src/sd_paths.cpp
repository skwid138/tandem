#include "sd_paths.hpp"

namespace tandem::cardputer {

std::optional<std::string> joinSdPath(const std::string& root, const std::string& relative) {
  if (relative.empty() || relative.front() == '/' || relative.find('\\') != std::string::npos) {
    return std::nullopt;
  }
  std::size_t start = 0;
  while (start <= relative.size()) {
    std::size_t end = relative.find('/', start);
    if (end == std::string::npos) {
      end = relative.size();
    }
    const std::string part = relative.substr(start, end - start);
    if (part == ".." || part == ".") {
      return std::nullopt;
    }
    start = end + 1;
  }
  return root + "/" + relative;
}

std::vector<std::string> parentDirectories(const std::string& root, const std::string& relative) {
  std::vector<std::string> dirs;
  std::size_t slash = relative.find('/');
  while (slash != std::string::npos) {
    dirs.push_back(root + "/" + relative.substr(0, slash));
    slash = relative.find('/', slash + 1);
  }
  return dirs;
}

}  // namespace tandem::cardputer

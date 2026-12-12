#pragma once

// Path rules for the SD-card Storage. Pure C++, covered by the host tests.

#include <optional>
#include <string>
#include <vector>

namespace tandem::cardputer {

// Joins a Storage path to `root` (a VFS path such as "/sd/tandem/adventures").
// Like HostStorage, it refuses empty and absolute paths and any ".."
// component, so content can't reach files outside its root. It also refuses
// "." components and backslashes, because FatFs treats '\' as a separator too.
std::optional<std::string> joinSdPath(const std::string& root, const std::string& relative);

// The directories that must exist before `relative` can be created under
// `root`, outermost first, as full paths: "example/slot0/a.sav" gives
// {root/example, root/example/slot0}. Assumes joinSdPath accepted `relative`.
std::vector<std::string> parentDirectories(const std::string& root, const std::string& relative);

}  // namespace tandem::cardputer

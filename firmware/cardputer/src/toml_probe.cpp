// Only in env:cardputer-tomlprobe, so the normal firmware carries no toml++
// code until the engine's loader brings it.
#if defined(TANDEM_TOML_PROBE)

#include "toml_probe.hpp"

#include <cstdarg>
#include <cstdio>
#include <string_view>

#include <esp_heap_caps.h>
#include <toml.hpp>

namespace tandem::cardputer {

namespace {

constexpr std::uint32_t kHeapCaps = MALLOC_CAP_8BIT;

struct Counts {
  int scenes = 0;
  int actions = 0;
  int items = 0;
  std::size_t textBytes = 0;
};

void countText(const toml::node_view<toml::node>& node, Counts& c) {
  if (auto s = node.value<std::string_view>()) {
    c.textBytes += s->size();
  }
}

// Walks a role file the way a loader would: every scene's fields, details
// and actions, and every item.
void walkRole(toml::table& role, Counts& c) {
  if (auto* scenes = role["scenes"].as_table()) {
    for (auto&& [id, node] : *scenes) {
      auto* scene = node.as_table();
      if (!scene) continue;
      ++c.scenes;
      countText((*scene)["title"], c);
      countText((*scene)["text"], c);
      (void)(*scene)["ending"].value_or(false);
      if (auto* details = (*scene)["details"].as_array()) {
        for (auto& d : *details) {
          if (auto* t = d.as_table()) countText((*t)["text"], c);
        }
      }
      if (auto* actions = (*scene)["actions"].as_array()) {
        for (auto& a : *actions) {
          auto* t = a.as_table();
          if (!t) continue;
          ++c.actions;
          for (const char* key : {"label", "text", "prompt", "wrong_text", "goto", "clue"}) {
            countText((*t)[key], c);
          }
          (void)(*t)["max_length"].value_or(std::int64_t{24});
          for (const char* key : {"show_if", "set", "clear", "give", "take", "answers"}) {
            if (auto* list = (*t)[key].as_array()) {
              for (auto& e : *list) {
                if (auto s = e.value<std::string_view>()) c.textBytes += s->size();
              }
            }
          }
        }
      }
    }
  }
  if (auto* items = role["items"].as_table()) {
    for (auto&& [id, node] : *items) {
      if (auto* t = node.as_table()) {
        ++c.items;
        countText((*t)["name"], c);
        countText((*t)["description"], c);
      }
    }
  }
}

const char* baseName(const std::string& path) {
  const auto slash = path.rfind('/');
  return path.c_str() + (slash == std::string::npos ? 0 : slash + 1);
}

void appendLine(std::string& out, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void appendLine(std::string& out, const char* fmt, ...) {
  char line[96];
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(line, sizeof line, fmt, args);
  va_end(args);
  out += line;
  out += '\n';
}

// Parses one file, reports its size, what it holds and the heap the parsed
// tree occupied while alive.
bool probeFile(Storage& content, const std::string& path, std::string& out, bool isRole,
               std::string* roleFilesOut) {
  const auto text = content.read(path);
  if (!text) {
    appendLine(out, "%s unreadable", baseName(path));
    return false;
  }
  const std::size_t freeBefore = heap_caps_get_free_size(kHeapCaps);
  bool ok = false;
  {
    toml::parse_result result = toml::parse(std::string_view(*text), std::string_view(path));
    const std::size_t freeParsed = heap_caps_get_free_size(kHeapCaps);
    if (!result) {
      appendLine(out, "%s:%u: %.*s", baseName(path), static_cast<unsigned>(result.error().source().begin.line),
                 static_cast<int>(result.error().description().size()), result.error().description().data());
    } else {
      toml::table& tbl = result.table();
      Counts c;
      if (isRole) {
        walkRole(tbl, c);
      } else if (auto* roles = tbl["roles"].as_array()) {
        for (auto& r : *roles) {
          if (auto* t = r.as_table()) {
            if (auto file = (*t)["file"].value<std::string_view>()) {
              *roleFilesOut += std::string(*file);
              *roleFilesOut += '\n';
            }
          }
        }
      }
      appendLine(out, "%s %uB tree %uB", baseName(path), static_cast<unsigned>(text->size()),
                 static_cast<unsigned>(freeBefore - freeParsed));
      if (isRole) {
        appendLine(out, " %d scenes %d actions %d items %uB", c.scenes, c.actions, c.items,
                   static_cast<unsigned>(c.textBytes));
      }
      ok = true;
    }
  }
  return ok;
}

}  // namespace

TomlProbeReport runTomlProbe(Storage& content, const std::string& adventureDir) {
  TomlProbeReport report;
  const std::size_t minBefore = heap_caps_get_minimum_free_size(kHeapCaps);
  std::string roleFiles;
  bool ok = probeFile(content, adventureDir + "/adventure.toml", report.summary, false, &roleFiles);
  std::size_t start = 0;
  while (ok && start < roleFiles.size()) {
    const std::size_t end = roleFiles.find('\n', start);
    ok = probeFile(content, adventureDir + "/" + roleFiles.substr(start, end - start), report.summary, true, nullptr);
    start = end + 1;
  }
  const std::size_t minAfter = heap_caps_get_minimum_free_size(kHeapCaps);
  appendLine(report.summary, "heap %u, low %u->%u", static_cast<unsigned>(heap_caps_get_free_size(kHeapCaps)),
             static_cast<unsigned>(minBefore), static_cast<unsigned>(minAfter));
  report.ok = ok;
  return report;
}

}  // namespace tandem::cardputer

#endif  // TANDEM_TOML_PROBE

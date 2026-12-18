// The host compiler of role packages. See package_writer.hpp for the layout
// and the checks.

#include "package_writer.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "package.hpp"
#include "role_source.hpp"
#include "rules.hpp"
#include "save.hpp"  // crc32, encodeSaveRecord, kMaxSaveRecordBytes

namespace tandem::host {

namespace {

using Bytes = std::vector<std::uint8_t>;

void put16(Bytes& b, std::size_t at, std::uint32_t v) {
  b[at] = static_cast<std::uint8_t>(v);
  b[at + 1] = static_cast<std::uint8_t>(v >> 8);
}
void put32(Bytes& b, std::size_t at, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
  }
}
void add16(Bytes& b, std::uint32_t v) {
  b.push_back(static_cast<std::uint8_t>(v));
  b.push_back(static_cast<std::uint8_t>(v >> 8));
}
void add32(Bytes& b, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  }
}
void pad4(Bytes& b) {
  while (b.size() % 4 != 0) {
    b.push_back(0);
  }
}

std::uint32_t u32(std::size_t n) { return static_cast<std::uint32_t>(n); }

// A deduplicated string pool; refs are (offset, length). Strings go in, in
// the order they are first met, so the pool is a function of the content.
class Pool {
 public:
  std::pair<std::uint32_t, std::uint32_t> ref(std::string_view s) {
    if (s.empty()) {
      return {0, 0};
    }
    const auto it = at_.find(std::string(s));
    if (it != at_.end()) {
      return {it->second, u32(s.size())};
    }
    const std::uint32_t off = u32(bytes_.size());
    bytes_.insert(bytes_.end(), s.begin(), s.end());
    at_.emplace(std::string(s), off);
    return {off, u32(s.size())};
  }
  const Bytes& bytes() const { return bytes_; }

 private:
  Bytes bytes_;
  std::map<std::string, std::uint32_t> at_;
};

void addRef(Bytes& b, Pool& pool, std::string_view s) {
  const auto r = pool.ref(s);
  add32(b, r.first);
  add32(b, r.second);
}

std::uint64_t fnv1a64(const Bytes& b) {
  std::uint64_t h = 0xcbf29ce484222325ull;
  for (std::uint8_t c : b) {
    h ^= c;
    h *= 0x100000001b3ull;
  }
  return h;
}

std::uint32_t crcOf(const Bytes& b, std::size_t at, std::size_t n) {
  return detail::crc32(std::string_view(reinterpret_cast<const char*>(b.data() + at), n));
}

constexpr std::size_t kHeaderBytes = 64;
constexpr std::size_t kChunkHead = 68;
constexpr std::uint16_t kNone = 0xFFFF;

// One scene's chunk, digest zero.
Bytes writeChunk(const detail::Scene& scene, std::uint32_t index) {
  Pool pool;
  Bytes details, actions, conds, effects, answers;
  auto addConds = [&](const std::vector<detail::Condition>& list, Bytes& to) {
    add16(to, u32(conds.size() / 4));
    add16(to, u32(list.size()));
    for (const detail::Condition& c : list) {
      conds.push_back(c.kind == detail::Condition::Kind::Item ? 1 : 0);
      conds.push_back(c.negated ? 1 : 0);
      add16(conds, c.index);
    }
  };
  auto addIndices = [&](const std::vector<std::uint16_t>& list, Bytes& to) {
    add16(to, u32(effects.size() / 2));
    add16(to, u32(list.size()));
    for (std::uint16_t v : list) {
      add16(effects, v);
    }
  };
  for (const detail::Detail& d : scene.details) {
    addConds(d.showIf, details);
    addRef(details, pool, d.text);
  }
  for (const detail::Action& a : scene.actions) {
    addRef(actions, pool, a.label);
    addRef(actions, pool, a.text);
    addRef(actions, pool, a.isPrompt ? std::string_view(a.prompt) : std::string_view());
    addRef(actions, pool, a.isPrompt ? std::string_view(a.wrongText) : std::string_view());
    addConds(a.showIf, actions);
    addIndices(a.clear, actions);
    addIndices(a.set, actions);
    addIndices(a.take, actions);
    addIndices(a.give, actions);
    add16(actions, u32(answers.size() / 8));
    add16(actions, a.isPrompt ? u32(a.answers.size()) : 0);
    if (a.isPrompt) {
      for (const std::string& answer : a.answers) {
        addRef(answers, pool, answer);
      }
    }
    add16(actions, a.gotoScene >= 0 ? static_cast<std::uint32_t>(a.gotoScene) : kNone);
    actions.push_back(a.isPrompt ? 1 : 0);
    actions.push_back(a.maxLength);
    add16(actions, kNone);  // no record
    add16(actions, 0);
  }
  const std::uint32_t effectCount = u32(effects.size() / 2);
  pad4(effects);

  Bytes c;
  c.insert(c.end(), {'S', 'C', 'N', '2'});
  add32(c, index);
  add32(c, scene.ending ? 1 : 0);
  c.resize(c.size() + 8, 0);  // the digest, filled in last
  add32(c, u32(scene.details.size()));
  add32(c, u32(scene.actions.size()));
  add32(c, u32(conds.size() / 4));
  add32(c, effectCount);
  add32(c, u32(answers.size() / 8));
  add32(c, 0);  // records
  add32(c, 0);  // record bytes
  const std::size_t poolSizeAt = c.size();
  add32(c, 0);  // string bytes, below
  addRef(c, pool, scene.title);
  addRef(c, pool, scene.text);
  for (const Bytes* part : {&details, &actions, &conds, &effects, &answers}) {
    c.insert(c.end(), part->begin(), part->end());
  }
  put32(c, poolSizeAt, u32(pool.bytes().size()));
  c.insert(c.end(), pool.bytes().begin(), pool.bytes().end());
  return c;
}

// ---- the read-back comparison --------------------------------------------------

struct Mismatch {
  std::string where;
  bool found = false;
  void at(const std::string& w) {
    if (!found) {
      found = true;
      where = w;
    }
  }
};

bool sameConditions(detail::ConditionList a, detail::ConditionList b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t k = 0; k < a.size(); ++k) {
    if (a[k].kind != b[k].kind || a[k].negated != b[k].negated || a[k].index != b[k].index) {
      return false;
    }
  }
  return true;
}

bool sameIndices(detail::IndexList a, detail::IndexList b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t k = 0; k < a.size(); ++k) {
    if (a[k] != b[k]) {
      return false;
    }
  }
  return true;
}

// Every field the rules and the screens read, through the same refs Game
// reads: the model's (TOML) against the package's.
void compareScene(const detail::SceneRef& m, const detail::SceneRef& p, const std::string& id, Mismatch& out) {
  const std::string w = "scene '" + id + "'";
  if (m.title() != p.title() || m.text() != p.text() || m.ending() != p.ending()) {
    out.at(w);
  }
  if (m.detailCount() != p.detailCount()) {
    out.at(w + ", its details");
    return;
  }
  for (std::size_t d = 0; d < m.detailCount(); ++d) {
    if (m.detailText(d) != p.detailText(d) || !sameConditions(m.detailShowIf(d), p.detailShowIf(d))) {
      out.at(w + ", detail " + std::to_string(d + 1));
    }
  }
  if (m.actionCount() != p.actionCount()) {
    out.at(w + ", its actions");
    return;
  }
  for (std::size_t a = 0; a < m.actionCount(); ++a) {
    const detail::ActionRef x = m.action(a);
    const detail::ActionRef y = p.action(a);
    const std::string wa = w + ", action " + std::to_string(a + 1);
    if (x.label() != y.label() || x.text() != y.text() || x.gotoScene() != y.gotoScene() ||
        x.isPrompt() != y.isPrompt() || x.maxLength() != y.maxLength() ||
        !sameConditions(x.showIf(), y.showIf()) || !sameIndices(x.clear(), y.clear()) ||
        !sameIndices(x.set(), y.set()) || !sameIndices(x.take(), y.take()) || !sameIndices(x.give(), y.give())) {
      out.at(wa);
      continue;
    }
    // A prompt's text, answers and wrong text are read only for a prompt.
    if (x.isPrompt()) {
      bool same = x.prompt() == y.prompt() && x.wrongText() == y.wrongText() && x.answerCount() == y.answerCount();
      for (std::size_t k = 0; same && k < x.answerCount(); ++k) {
        same = x.answer(k) == y.answer(k);
      }
      if (!same) {
        out.at(wa + ", its prompt");
      }
    } else if (y.answerCount() != 0 || !y.prompt().empty() || !y.wrongText().empty()) {
      out.at(wa + ", prompt fields without a prompt");
    }
  }
}

void compareRole(const detail::RoleContent& role, const detail::pkg::WholeImage& image,
                 const detail::Adventure& adventure, const detail::RoleInfo& info, Mismatch& out) {
  const detail::pkg::Global& g = image.global();
  if (g.adventureId() != adventure.id || g.roleId() != info.id) {
    out.at("its identity");
  }
  if (g.counts().scenes != role.scenes.size() || g.counts().items != role.items.size() ||
      g.counts().flags != role.flags.size() || g.counts().start != role.start) {
    out.at("its counts");
    return;
  }
  for (std::size_t i = 0; i < role.items.size(); ++i) {
    const auto k = static_cast<std::uint32_t>(i);
    if (g.itemId(k) != role.items[i].id || g.itemName(k) != role.items[i].name ||
        g.itemDescription(k) != role.items[i].description) {
      out.at("item '" + role.items[i].id + "'");
    }
  }
  for (std::size_t i = 0; i < role.flags.size(); ++i) {
    if (g.flagName(static_cast<std::uint32_t>(i)) != role.flags[i]) {
      out.at("flag '" + role.flags[i] + "'");
    }
  }
  for (std::size_t s = 0; s < role.scenes.size(); ++s) {
    detail::pkg::SceneView v;
    if (g.sceneId(static_cast<std::uint32_t>(s)) != role.scenes[s].id || !image.scene(static_cast<std::uint32_t>(s), v)) {
      out.at("scene '" + role.scenes[s].id + "', its id");
      continue;
    }
    compareScene(detail::SceneRef(role.scenes[s]), detail::SceneRef(v), role.scenes[s].id, out);
  }
}

std::uint32_t rd32(const std::string& b, std::size_t at) {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[at + static_cast<std::size_t>(i)])) << (8 * i);
  }
  return v;
}

}  // namespace

std::string writePackage(const detail::Adventure& adventure, const detail::RoleInfo& info,
                         const detail::RoleContent& role) {
  std::vector<Bytes> chunks;
  chunks.reserve(role.scenes.size());
  std::size_t maxChunk = kChunkHead;
  for (std::size_t s = 0; s < role.scenes.size(); ++s) {
    chunks.push_back(writeChunk(role.scenes[s], u32(s)));
    maxChunk = std::max(maxChunk, chunks.back().size());
  }

  Pool pool;
  Bytes g;
  add32(g, u32(role.scenes.size()));
  add32(g, u32(role.items.size()));
  add32(g, u32(role.flags.size()));
  add32(g, role.start);
  const std::size_t poolSizeAt = g.size();
  add32(g, 0);
  addRef(g, pool, adventure.id);
  addRef(g, pool, info.id);
  const std::size_t indexAt = g.size();
  for (const detail::Scene& scene : role.scenes) {
    addRef(g, pool, scene.id);
    add32(g, 0);  // offset, size, CRC: below
    add32(g, 0);
    add32(g, 0);
  }
  for (const detail::Item& item : role.items) {
    addRef(g, pool, item.id);
    addRef(g, pool, item.name);
    addRef(g, pool, item.description);
  }
  for (const std::string& flag : role.flags) {
    addRef(g, pool, flag);
  }
  put32(g, poolSizeAt, u32(pool.bytes().size()));
  g.insert(g.end(), pool.bytes().begin(), pool.bytes().end());

  // Offsets: header, global section, then the chunks in index order.
  std::size_t offset = kHeaderBytes + g.size();
  for (std::size_t s = 0; s < chunks.size(); ++s) {
    put32(g, indexAt + 20 * s + 8, u32(offset));
    put32(g, indexAt + 20 * s + 12, u32(chunks[s].size()));
    offset += chunks[s].size();
  }
  const std::size_t fileBytes = offset;

  Bytes h(kHeaderBytes, 0);
  std::memcpy(h.data(), "TNDMPKG\0", 8);
  put16(h, 8, detail::pkg::kContainerVersion);
  put16(h, 10, detail::pkg::kReaderVersion);
  put16(h, 12, static_cast<std::uint32_t>(detail::kSupportedFormat));
  put16(h, 14, kHeaderBytes);
  put32(h, 16, u32(fileBytes));
  put32(h, 20, kHeaderBytes);
  put32(h, 24, u32(g.size()));
  put32(h, 32, u32(chunks.size()));
  put32(h, 36, u32(maxChunk));

  // The digest: of everything, with the digest and the CRCs still zero.
  Bytes all;
  all.reserve(fileBytes);
  all.insert(all.end(), h.begin(), h.end());
  all.insert(all.end(), g.begin(), g.end());
  for (const Bytes& c : chunks) {
    all.insert(all.end(), c.begin(), c.end());
  }
  const std::uint64_t digest = fnv1a64(all);
  auto putDigest = [&](Bytes& b, std::size_t at) {
    for (int i = 0; i < 8; ++i) {
      b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(digest >> (8 * i));
    }
  };
  putDigest(h, 40);
  for (std::size_t s = 0; s < chunks.size(); ++s) {
    putDigest(chunks[s], 12);
    put32(g, indexAt + 20 * s + 16, crcOf(chunks[s], 0, chunks[s].size()));
  }
  put32(h, 28, crcOf(g, 0, g.size()));
  put32(h, 60, crcOf(h, 0, 60));

  std::string out;
  out.reserve(fileBytes);
  out.append(reinterpret_cast<const char*>(h.data()), h.size());
  out.append(reinterpret_cast<const char*>(g.data()), g.size());
  for (const Bytes& c : chunks) {
    out.append(reinterpret_cast<const char*>(c.data()), c.size());
  }
  return out;
}

std::size_t worstCaseSaveRecordBytes(const detail::Adventure& adventure, const detail::RoleInfo& info,
                                     const detail::RoleContent& role) {
  // The validator's rule (tools/validate save_record.py), through the
  // engine's own encoder: flags only read or cleared, and items never given,
  // can't be in a record play makes.
  std::set<std::string> flags;
  std::set<std::string> items;
  std::string scene;
  for (const detail::Scene& s : role.scenes) {
    if (s.id.size() > scene.size()) {
      scene = s.id;
    }
    for (const detail::Action& a : s.actions) {
      for (std::uint16_t f : a.set) {
        flags.insert(role.flags[f]);
      }
      for (std::uint16_t i : a.give) {
        items.insert(role.items[i].id);
      }
    }
  }
  detail::PortableState state;
  state.scene = scene;
  state.flags.assign(flags.begin(), flags.end());
  state.items.assign(items.begin(), items.end());
  return detail::encodeSaveRecord(std::numeric_limits<std::uint64_t>::max(), adventure.id, info.id, state).size();
}

bool checkPackage(const std::string& package, const detail::Adventure& adventure, const detail::RoleInfo& info,
                  const detail::RoleContent& role, const std::string& source, std::string& error) {
  const detail::pkg::Limits limits;
  if (package.size() > limits.maxFileBytes) {
    error = source + ": the role compiles to a package of " + std::to_string(package.size()) +
            " bytes, more than the " + std::to_string(limits.maxFileBytes) +
            " a role package may take on the device. Move scenes to another role or adventure, or shorten text.";
    return false;
  }
  const std::size_t record = worstCaseSaveRecordBytes(adventure, info, role);
  if (record > detail::kMaxSaveRecordBytes) {
    error = source + ": with every flag its actions set and every item they give held at once, in its longest " +
            "scene, a save of this role's progress would take " + std::to_string(record) + " bytes, more than the " +
            std::to_string(detail::kMaxSaveRecordBytes) +
            " a save can hold, so saving could fail in play. Use shorter flag, item or scene ids, or fewer flags.";
    return false;
  }
  // The device's reader, with the device's limits: whatever it would refuse
  // is refused here, before an author stages it.
  detail::pkg::WholeImage image;
  detail::pkg::Problem why = detail::pkg::Problem::None;
  if (!image.adopt(package, limits, why)) {
    error = source + ": the compiled package would be refused on the device: " + detail::pkg::describe(why);
    if (why == detail::pkg::Problem::TooLarge) {
      error += " (a scene's text over " + std::to_string(detail::pkg::kMaxSceneTextBytes) +
               " bytes, or the item texts together over " + std::to_string(detail::pkg::kMaxItemTextBytes) + ")";
    }
    return false;
  }
  Mismatch mismatch;
  compareRole(role, image, adventure, info, mismatch);
  if (mismatch.found) {
    // A compiler defect, never an author's: the package would play
    // differently from its TOML.
    error = source + ": internal error: the compiled package differs from the TOML at " + mismatch.where;
    return false;
  }
  return true;
}

bool compileRole(Storage& storage, const std::string& dir, const std::string& roleId, std::string& package,
                 std::string& error, PackageStats* stats, const detail::RoleLimits& limits) {
  package.clear();
  detail::Adventure adventure;
  if (!detail::loadAdventure(storage, dir, adventure, error)) {
    return false;
  }
  const int index = adventure.findRole(roleId);
  if (index < 0) {
    error = detail::contentPath(dir, "adventure.toml") + ": there is no role '" + roleId + "'";
    return false;
  }
  const detail::RoleInfo& info = adventure.roles[static_cast<std::size_t>(index)];
  detail::RoleContent role;
  if (!detail::loadRole(storage, adventure, info, role, error, limits)) {
    return false;
  }
  std::string written = writePackage(adventure, info, role);
  if (!checkPackage(written, adventure, info, role, detail::contentPath(dir, info.file), error)) {
    return false;
  }
  if (stats != nullptr) {
    const ReadResult source = storage.read(detail::contentPath(dir, info.file), limits.maxBytes);
    stats->sourceBytes = source.ok() ? source.data.size() : 0;
    stats->packageBytes = written.size();
    stats->globalBytes = rd32(written, 24);
    stats->largestChunk = rd32(written, 36);
    stats->scenes = role.scenes.size();
    stats->items = role.items.size();
    stats->flags = role.flags.size();
    stats->saveRecordBytes = worstCaseSaveRecordBytes(adventure, info, role);
  }
  package = std::move(written);
  return true;
}

namespace {

std::string lowercase(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return s;
}

}  // namespace

ReadResult ReadOnce::read(const std::string& path, std::size_t maxBytes) {
  auto it = files_.find(path);
  // A file too large for an earlier, smaller limit was never read: read it
  // under this one.
  if (it == files_.end() ||
      (it->second.result.status == ReadResult::Status::TooLarge && maxBytes > it->second.maxBytes)) {
    it = files_.insert_or_assign(path, Read{from_.read(path, maxBytes), maxBytes}).first;
  }
  ReadResult r = it->second.result;
  if (r.ok() && r.data.size() > maxBytes) {
    r.status = ReadResult::Status::TooLarge;
    r.data.clear();
  }
  return r;
}

const detail::RoleInfo* roleForPackage(const detail::Adventure& adventure, const std::string& packageFile) {
  for (const detail::RoleInfo& r : adventure.roles) {
    if (detail::packageFileFor(r.file) == packageFile) {
      return &r;
    }
  }
  return nullptr;
}

bool packageNamesDistinct(const detail::Adventure& adventure, const std::string& dir, std::string& error) {
  for (std::size_t i = 0; i < adventure.roles.size(); ++i) {
    const std::string name = detail::packageFileFor(adventure.roles[i].file);
    for (std::size_t j = 0; j < i; ++j) {
      if (lowercase(name) == lowercase(detail::packageFileFor(adventure.roles[j].file))) {
        error = detail::contentPath(dir, "adventure.toml") + ": the roles '" + adventure.roles[j].id + "' and '" +
                adventure.roles[i].id + "' would both be staged as " + name +
                " (the card doesn't tell names apart by case); give each role its own file name";
        return false;
      }
    }
  }
  return true;
}

bool compileAdventure(Storage& storage, const std::string& dir, std::string& adventureToml,
                      std::vector<CompiledRole>& roles, std::string& error, const detail::RoleLimits& limits) {
  roles.clear();
  adventureToml.clear();
  ReadOnce snapshot(storage);
  detail::Adventure adventure;
  if (!detail::loadAdventure(snapshot, dir, adventure, error) || !packageNamesDistinct(adventure, dir, error)) {
    return false;
  }
  std::vector<CompiledRole> out;
  for (const detail::RoleInfo& info : adventure.roles) {
    CompiledRole r;
    r.id = info.id;
    r.sourceFile = info.file;
    r.packageFile = detail::packageFileFor(info.file);
    if (!compileRole(snapshot, dir, info.id, r.package, error, &r.stats, limits)) {
      return false;
    }
    r.source = snapshot.read(detail::contentPath(dir, info.file), limits.maxBytes).data;
    out.push_back(std::move(r));
  }
  adventureToml = snapshot.read(detail::contentPath(dir, "adventure.toml"), detail::kMaxAdventureFileBytes).data;
  roles = std::move(out);
  return true;
}

}  // namespace tandem::host

#include "loader.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "text.hpp"
#include "toml_config.hpp"

namespace tandem::detail {

int RoleContent::findScene(std::string_view sceneId) const {
  for (std::size_t i = 0; i < scenes.size(); ++i) {
    if (scenes[i].id == sceneId) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

int RoleContent::findItem(std::string_view itemId) const {
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (items[i].id == itemId) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

int RoleContent::findFlag(std::string_view name) const {
  for (std::size_t i = 0; i < flags.size(); ++i) {
    if (flags[i] == name) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

int Adventure::findRole(std::string_view roleId) const {
  for (std::size_t i = 0; i < roles.size(); ++i) {
    if (roles[i].id == roleId) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

std::string contentPath(const std::string& dir, const std::string& file) {
  std::string path = dir;
  while (!path.empty() && path.back() == '/') {
    path.pop_back();
  }
  if (!path.empty()) {
    path.push_back('/');
  }
  path += file;
  return path;
}

namespace {

// Indices are 16-bit to keep conditions and effects small; no adventure that
// fits the device comes near this.
constexpr std::size_t kMaxIndexed = 65535;

std::string quoted(std::string_view s) {
  std::string q = "'";
  q.append(s.data(), s.size());
  q.push_back('\'');
  return q;
}

// Builds error messages for one file.
class Ctx {
 public:
  Ctx(std::string file, std::string& error) : file_(std::move(file)), error_(error) {}

  const std::string& file() const { return file_; }

  bool fail(const toml::node* at, const std::string& where, const std::string& problem) {
    return failAtLine(at != nullptr ? at->source().begin.line : 0, where, problem);
  }

  bool failAtLine(std::uint32_t line, const std::string& where, const std::string& problem) {
    error_ = file_;
    if (line != 0) {
      error_ += ", line " + std::to_string(line);
    }
    error_ += ": ";
    if (!where.empty()) {
      error_ += where + ": ";
    }
    error_ += problem;
    return false;
  }

 private:
  std::string file_;
  std::string& error_;
};

// Reads and parses one file of at most `limit` bytes (`kind` names the file
// in the message). The returned tree is dropped by the caller as soon as the
// model is built.
bool readAndParse(Storage& storage, Ctx& c, std::size_t limit, const char* kind,
                  std::optional<toml::parse_result>& out) {
  ReadResult text = storage.read(c.file(), limit);
  switch (text.status) {
    case ReadResult::Status::Ok:
      break;
    case ReadResult::Status::Missing:
      return c.fail(nullptr, "", "file not found");
    case ReadResult::Status::TooLarge:
      return c.fail(nullptr, "",
                    "the file is larger than " + std::to_string(limit) + " bytes, the limit for " + kind);
    case ReadResult::Status::Failed:
      return c.fail(nullptr, "", "the file can't be read");
  }
  out.emplace(toml::parse(std::string_view(text.data)));
  if (!*out) {
    const toml::parse_error& e = out->error();
    return c.failAtLine(e.source().begin.line, "", "not valid TOML: " + std::string(e.description()));
  }
  return true;
}

// Sets `out` to the string at `key`, or to nullptr when the key is absent.
bool optString(Ctx& c, const toml::table& t, std::string_view key, const std::string& where,
               const std::string*& out) {
  out = nullptr;
  const toml::node* n = t.get(key);
  if (n == nullptr) {
    return true;
  }
  if (!n->is_string()) {
    return c.fail(n, where, quoted(key) + " must be a string");
  }
  out = &n->as_string()->get();
  return true;
}

bool reqString(Ctx& c, const toml::table& t, std::string_view key, const std::string& where,
               const std::string*& out) {
  if (!optString(c, t, key, where, out)) {
    return false;
  }
  if (out == nullptr) {
    return c.fail(&t, where, "missing " + quoted(key));
  }
  return true;
}

enum class Shape { OneLine, Paragraphs };

// A required display string: normalized, and not blank.
bool reqText(Ctx& c, const toml::table& t, std::string_view key, const std::string& where, Shape shape,
             std::string& out) {
  const std::string* raw = nullptr;
  if (!reqString(c, t, key, where, raw)) {
    return false;
  }
  out = shape == Shape::OneLine ? normalizeLine(*raw) : normalizeText(*raw);
  if (out.empty()) {
    return c.fail(t.get(key), where, quoted(key) + " is empty");
  }
  return true;
}

bool reqIdentifier(Ctx& c, const toml::table& t, std::string_view key, const std::string& where,
                   std::string& out) {
  const std::string* raw = nullptr;
  if (!reqString(c, t, key, where, raw)) {
    return false;
  }
  if (!isIdentifier(*raw)) {
    return c.fail(t.get(key), where, quoted(key) + " " + quoted(*raw) + " must match [a-z][a-z0-9_]*");
  }
  out = *raw;
  return true;
}

// Calls fn(node, string) for each element of an optional array of strings.
template <typename Fn>
bool forEachString(Ctx& c, const toml::table& t, std::string_view key, const std::string& where, Fn&& fn) {
  const toml::node* n = t.get(key);
  if (n == nullptr) {
    return true;
  }
  const toml::array* arr = n->as_array();
  if (arr == nullptr) {
    return c.fail(n, where, quoted(key) + " must be an array of strings");
  }
  for (const toml::node& el : *arr) {
    if (!el.is_string()) {
      return c.fail(&el, where, quoted(key) + " must be an array of strings");
    }
    if (!fn(el, el.as_string()->get())) {
      return false;
    }
  }
  return true;
}

// Calls fn(table, oneBasedIndex) for each element of an optional array of
// tables ([[...]] or an array of inline tables).
template <typename Fn>
bool forEachTable(Ctx& c, const toml::table& t, std::string_view key, const std::string& where, Fn&& fn) {
  const toml::node* n = t.get(key);
  if (n == nullptr) {
    return true;
  }
  const toml::array* arr = n->as_array();
  if (arr == nullptr) {
    return c.fail(n, where, quoted(key) + " must be an array of tables");
  }
  std::size_t index = 0;
  for (const toml::node& el : *arr) {
    ++index;
    const toml::table* tbl = el.as_table();
    if (tbl == nullptr) {
      return c.fail(&el, where, quoted(key) + " must be an array of tables");
    }
    if (!fn(*tbl, index)) {
      return false;
    }
  }
  return true;
}

// The entries of a table in file order. toml++ keeps tables sorted by key,
// but authors order scenes and items deliberately (the inventory shows items
// in file order).
std::vector<std::pair<const toml::key*, const toml::node*>> inFileOrder(const toml::table& t) {
  std::vector<std::pair<const toml::key*, const toml::node*>> entries;
  entries.reserve(t.size());
  for (auto&& [k, v] : t) {
    entries.emplace_back(&k, &v);
  }
  std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
    const toml::source_position pa = a.second->source().begin;
    const toml::source_position pb = b.second->source().begin;
    return pa.line != pb.line ? pa.line < pb.line : pa.column < pb.column;
  });
  return entries;
}

// The flag's index, adding it on first use.
bool flagIndex(Ctx& c, const toml::node& at, const std::string& where, RoleContent& role, std::string_view name,
               std::uint16_t& out) {
  int i = role.findFlag(name);
  if (i < 0) {
    if (role.flags.size() >= kMaxIndexed) {
      return c.fail(&at, where, "too many flags");
    }
    role.flags.emplace_back(name);
    i = static_cast<int>(role.flags.size() - 1);
  }
  out = static_cast<std::uint16_t>(i);
  return true;
}

bool parseConditions(Ctx& c, const toml::table& t, const std::string& where, RoleContent& role,
                     std::vector<Condition>& out) {
  return forEachString(c, t, "show_if", where, [&](const toml::node& n, const std::string& raw) {
    std::string_view s = raw;
    Condition cond;
    if (!s.empty() && s[0] == '!') {
      cond.negated = true;
      s.remove_prefix(1);
    }
    if (s.substr(0, 4) == "has:") {
      s.remove_prefix(4);
      const int item = role.findItem(s);
      if (item < 0) {
        return c.fail(&n, where, "show_if " + quoted(raw) + ": there is no item " + quoted(s) + " in this file");
      }
      cond.kind = Condition::Kind::Item;
      cond.index = static_cast<std::uint16_t>(item);
    } else {
      if (!isIdentifier(s)) {
        return c.fail(&n, where,
                      "show_if " + quoted(raw) + " is not a condition (use flag, !flag, has:item or !has:item)");
      }
      cond.kind = Condition::Kind::Flag;
      if (!flagIndex(c, n, where, role, s, cond.index)) {
        return false;
      }
    }
    out.push_back(cond);
    return true;
  });
}

bool parseFlagList(Ctx& c, const toml::table& t, std::string_view key, const std::string& where, RoleContent& role,
                   std::vector<std::uint16_t>& out) {
  return forEachString(c, t, key, where, [&](const toml::node& n, const std::string& name) {
    if (!isIdentifier(name)) {
      return c.fail(&n, where, quoted(key) + ": flag " + quoted(name) + " must match [a-z][a-z0-9_]*");
    }
    std::uint16_t index = 0;
    if (!flagIndex(c, n, where, role, name, index)) {
      return false;
    }
    out.push_back(index);
    return true;
  });
}

bool parseItemList(Ctx& c, const toml::table& t, std::string_view key, const std::string& where,
                   const RoleContent& role, std::vector<std::uint16_t>& out) {
  return forEachString(c, t, key, where, [&](const toml::node& n, const std::string& id) {
    const int item = role.findItem(id);
    if (item < 0) {
      return c.fail(&n, where, quoted(key) + ": there is no item " + quoted(id) + " in this file");
    }
    out.push_back(static_cast<std::uint16_t>(item));
    return true;
  });
}

bool parsePrompt(Ctx& c, const toml::table& t, const std::string& where, const Adventure& adventure,
                 const std::string& rawPrompt, Action& a) {
  a.isPrompt = true;
  a.prompt = normalizeText(rawPrompt);
  if (a.prompt.empty()) {
    return c.fail(t.get("prompt"), where, "'prompt' is empty");
  }

  if (const toml::node* n = t.get("max_length")) {
    if (!n->is_integer()) {
      return c.fail(n, where, "'max_length' must be an integer");
    }
    const std::int64_t v = n->as_integer()->get();
    if (v < 1 || v > kMaxMaxLength) {
      return c.fail(n, where, "'max_length' must be between 1 and " + std::to_string(kMaxMaxLength));
    }
    a.maxLength = static_cast<std::uint8_t>(v);
  }

  const toml::node* answers = t.get("answers");
  if (answers == nullptr) {
    return c.fail(&t, where, "a prompt needs 'answers'");
  }
  const toml::array* arr = answers->as_array();
  if (arr == nullptr || arr->empty()) {
    return c.fail(answers, where, "'answers' must be a non-empty array of strings");
  }
  for (const toml::node& el : *arr) {
    if (!el.is_string()) {
      return c.fail(&el, where, "'answers' must be a non-empty array of strings");
    }
    const std::string& raw = el.as_string()->get();
    // No typographic conversion for answers: the player has to be able to
    // type them (spec, "Matching answers").
    if (!isTypeable(raw)) {
      return c.fail(&el, where, "answer " + quoted(raw) + " must be printable ASCII");
    }
    std::string normalized = normalizeAnswer(raw);
    if (normalized.empty()) {
      return c.fail(&el, where, "an answer is empty");
    }
    // max_length limits what can be typed, so a longer answer could never
    // be entered. Compared after whitespace removal, as the spec says.
    if (normalized.size() > a.maxLength) {
      return c.fail(&el, where,
                    "answer " + quoted(raw) + " is longer than max_length " + std::to_string(a.maxLength));
    }
    a.answers.push_back(std::move(normalized));
  }

  const std::string* wrong = nullptr;
  if (!optString(c, t, "wrong_text", where, wrong)) {
    return false;
  }
  a.wrongText = wrong != nullptr ? normalizeText(*wrong) : std::string();
  if (a.wrongText.empty()) {
    a.wrongText = kDefaultWrongText;
  }

  // The clue is documentation for authors; the validator checks that the
  // answer really appears in the other role's scene. The engine reads only
  // this role's file, so it checks the shape and the role.
  const std::string* clue = nullptr;
  if (!optString(c, t, "clue", where, clue)) {
    return false;
  }
  if (clue != nullptr) {
    const std::size_t colon = clue->find(':');
    const bool shaped = colon != std::string::npos && isIdentifier(std::string_view(*clue).substr(0, colon)) &&
                        isIdentifier(std::string_view(*clue).substr(colon + 1));
    if (!shaped) {
      return c.fail(t.get("clue"), where, "'clue' " + quoted(*clue) + " must look like \"role:scene\"");
    }
    if (adventure.findRole(std::string_view(*clue).substr(0, colon)) < 0) {
      return c.fail(t.get("clue"), where, "'clue' " + quoted(*clue) + " names an unknown role");
    }
  }
  return true;
}

bool parseAction(Ctx& c, const toml::table& t, const std::string& where, const Adventure& adventure,
                 RoleContent& role, Action& a) {
  if (!reqText(c, t, "label", where, Shape::OneLine, a.label)) {
    return false;
  }
  if (!parseConditions(c, t, where, role, a.showIf)) {
    return false;
  }
  const std::string* text = nullptr;
  if (!optString(c, t, "text", where, text)) {
    return false;
  }
  if (text != nullptr) {
    a.text = normalizeText(*text);
  }
  if (!parseFlagList(c, t, "clear", where, role, a.clear) || !parseFlagList(c, t, "set", where, role, a.set) ||
      !parseItemList(c, t, "take", where, role, a.take) || !parseItemList(c, t, "give", where, role, a.give)) {
    return false;
  }
  const std::string* target = nullptr;
  if (!optString(c, t, "goto", where, target)) {
    return false;
  }
  if (target != nullptr) {
    a.gotoScene = role.findScene(*target);
    if (a.gotoScene < 0) {
      return c.fail(t.get("goto"), where, "'goto' " + quoted(*target) + " is not a scene in this file");
    }
  }
  const std::string* prompt = nullptr;
  if (!optString(c, t, "prompt", where, prompt)) {
    return false;
  }
  if (prompt != nullptr) {
    return parsePrompt(c, t, where, adventure, *prompt, a);
  }
  // max_length, wrong_text and clue without a prompt mean nothing; the
  // validator warns about them and the engine ignores them. Answers without
  // a prompt would be silently dead, so they are an error on both sides.
  if (t.get("answers") != nullptr) {
    return c.fail(t.get("answers"), where, "'answers' needs a 'prompt'");
  }
  return true;
}

bool parseScene(Ctx& c, const toml::table& t, const Adventure& adventure, RoleContent& role, Scene& scene) {
  const std::string where = "scene " + quoted(scene.id);
  if (!reqText(c, t, "title", where, Shape::OneLine, scene.title) ||
      !reqText(c, t, "text", where, Shape::Paragraphs, scene.text)) {
    return false;
  }
  if (const toml::node* n = t.get("ending")) {
    if (!n->is_boolean()) {
      return c.fail(n, where, "'ending' must be true or false");
    }
    scene.ending = n->as_boolean()->get();
  }
  bool ok = forEachTable(c, t, "details", where, [&](const toml::table& dt, std::size_t index) {
    const std::string dwhere = where + ", details " + std::to_string(index);
    Detail d;
    if (!parseConditions(c, dt, dwhere, role, d.showIf) ||
        !reqText(c, dt, "text", dwhere, Shape::Paragraphs, d.text)) {
      return false;
    }
    scene.details.push_back(std::move(d));
    return true;
  });
  if (!ok) {
    return false;
  }
  ok = forEachTable(c, t, "actions", where, [&](const toml::table& at, std::size_t index) {
    const std::string awhere = where + ", action " + std::to_string(index);
    Action a;
    if (!parseAction(c, at, awhere, adventure, role, a)) {
      return false;
    }
    scene.actions.push_back(std::move(a));
    return true;
  });
  if (!ok) {
    return false;
  }
  if (scene.ending && !scene.actions.empty()) {
    return c.fail(&t, where, "an ending scene can't have actions");
  }
  return true;
}

bool isPlainFileName(const std::string& name) {
  return !name.empty() && name[0] != '.' && name.find_first_of("/\\:") == std::string::npos;
}

}  // namespace

bool loadAdventure(Storage& storage, const std::string& dir, Adventure& out, std::string& error) {
  out = Adventure{};
  out.dir = dir;
  Ctx c(contentPath(dir, "adventure.toml"), error);
  std::optional<toml::parse_result> parsed;
  if (!readAndParse(storage, c, kMaxAdventureFileBytes, "adventure.toml", parsed)) {
    return false;
  }
  const toml::table& root = parsed->table();

  // The version comes first: content of an unknown version may be laid out
  // differently, so nothing else in it is meaningful.
  const toml::node* format = root.get("format");
  if (format == nullptr) {
    return c.fail(nullptr, "", "missing 'format'");
  }
  if (!format->is_integer()) {
    return c.fail(format, "", "'format' must be an integer");
  }
  if (format->as_integer()->get() != kSupportedFormat) {
    return c.fail(format, "",
                  "unsupported format " + std::to_string(format->as_integer()->get()) + " (this engine reads format " +
                      std::to_string(kSupportedFormat) + ")");
  }

  if (!reqIdentifier(c, root, "id", "", out.id) || !reqText(c, root, "title", "", Shape::OneLine, out.title)) {
    return false;
  }
  if (const toml::node* speed = root.get("text_speed")) {
    if (!speed->is_integer() || speed->as_integer()->get() < 0) {
      return c.fail(speed, "", "'text_speed' must be a whole number of characters per second, 0 or more");
    }
    const std::int64_t v = speed->as_integer()->get();
    out.textSpeed = v > kMaxTextSpeed ? kMaxTextSpeed : static_cast<std::uint32_t>(v);
  }

  const toml::node* roles = root.get("roles");
  if (roles == nullptr) {
    return c.fail(nullptr, "", "missing 'roles'");
  }
  const toml::array* arr = roles->as_array();
  if (arr == nullptr || arr->empty()) {
    return c.fail(roles, "", "'roles' must be one or more [[roles]] tables");
  }
  std::size_t index = 0;
  for (const toml::node& el : *arr) {
    ++index;
    const toml::table* rt = el.as_table();
    if (rt == nullptr) {
      return c.fail(&el, "", "'roles' must be one or more [[roles]] tables");
    }
    RoleInfo info;
    if (!reqIdentifier(c, *rt, "id", "role " + std::to_string(index), info.id)) {
      return false;
    }
    const std::string where = "role " + quoted(info.id);
    if (out.findRole(info.id) >= 0) {
      return c.fail(rt->get("id"), where, "another role has the same id");
    }
    const std::string* file = nullptr;
    if (!reqText(c, *rt, "name", where, Shape::OneLine, info.name) ||
        !reqText(c, *rt, "description", where, Shape::Paragraphs, info.description) ||
        !reqIdentifier(c, *rt, "start", where, info.start) || !reqString(c, *rt, "file", where, file)) {
      return false;
    }
    if (!isPlainFileName(*file)) {
      return c.fail(rt->get("file"), where, "'file' " + quoted(*file) + " must be a file name next to adventure.toml");
    }
    info.file = *file;
    out.roles.push_back(std::move(info));
  }
  return true;
}

bool loadRole(Storage& storage, const Adventure& adventure, const RoleInfo& info, RoleContent& out,
              std::string& error) {
  out = RoleContent{};
  Ctx c(contentPath(adventure.dir, info.file), error);
  std::optional<toml::parse_result> parsed;
  if (!readAndParse(storage, c, kMaxRoleFileBytes, "a role file", parsed)) {
    return false;
  }
  const toml::table& root = parsed->table();

  if (const toml::node* items = root.get("items")) {
    const toml::table* tbl = items->as_table();
    if (tbl == nullptr) {
      return c.fail(items, "", "'items' must be a table of items ([items.<id>])");
    }
    for (const auto& [key, node] : inFileOrder(*tbl)) {
      const std::string where = "item " + quoted(key->str());
      if (!isIdentifier(key->str())) {
        return c.fail(node, where, "item ids must match [a-z][a-z0-9_]*");
      }
      const toml::table* it = node->as_table();
      if (it == nullptr) {
        return c.fail(node, where, "an item must be a table with 'name' and 'description'");
      }
      if (out.items.size() >= kMaxIndexed) {
        return c.fail(node, where, "too many items");
      }
      Item item;
      item.id = std::string(key->str());
      if (!reqText(c, *it, "name", where, Shape::OneLine, item.name) ||
          !reqText(c, *it, "description", where, Shape::Paragraphs, item.description)) {
        return false;
      }
      out.items.push_back(std::move(item));
    }
  }

  const toml::node* scenes = root.get("scenes");
  if (scenes == nullptr) {
    return c.fail(nullptr, "", "missing 'scenes'");
  }
  const toml::table* stbl = scenes->as_table();
  if (stbl == nullptr || stbl->empty()) {
    return c.fail(scenes, "", "'scenes' must be one or more scene tables ([scenes.<id>])");
  }
  const auto entries = inFileOrder(*stbl);
  // All ids first, so a goto can name a scene further down the file.
  for (const auto& [key, node] : entries) {
    if (!isIdentifier(key->str())) {
      return c.fail(node, "scene " + quoted(key->str()), "scene ids must match [a-z][a-z0-9_]*");
    }
    if (!node->is_table()) {
      return c.fail(node, "scene " + quoted(key->str()), "a scene must be a table");
    }
    if (out.scenes.size() >= kMaxIndexed) {
      return c.fail(node, "", "too many scenes");
    }
    Scene scene;
    scene.id = std::string(key->str());
    out.scenes.push_back(std::move(scene));
  }
  for (std::size_t i = 0; i < entries.size(); ++i) {
    if (!parseScene(c, *entries[i].second->as_table(), adventure, out, out.scenes[i])) {
      return false;
    }
  }

  const int start = out.findScene(info.start);
  if (start < 0) {
    return c.fail(nullptr, "",
                  "role " + quoted(info.id) + " starts in scene " + quoted(info.start) +
                      " (adventure.toml), which is not in this file");
  }
  out.start = static_cast<std::uint16_t>(start);
  return true;
}

bool loadWalkthrough(Storage& storage, const std::string& dir, const std::string& roleId, WalkthroughSpec& out,
                     std::string& error) {
  out = WalkthroughSpec{};
  Ctx c(contentPath(dir, "walkthrough.toml"), error);
  std::optional<toml::parse_result> parsed;
  if (!readAndParse(storage, c, kMaxWalkthroughFileBytes, "walkthrough.toml", parsed)) {
    return false;
  }
  const toml::table& root = parsed->table();
  const toml::node* roles = root.get("roles");
  if (roles == nullptr || !roles->is_table()) {
    return c.fail(roles, "", "missing [roles.<id>] tables");
  }
  const toml::node* node = roles->as_table()->get(roleId);
  if (node == nullptr) {
    return c.fail(nullptr, "", "no walkthrough for role " + quoted(roleId));
  }
  const toml::table* rt = node->as_table();
  const std::string where = "role " + quoted(roleId);
  if (rt == nullptr) {
    return c.fail(node, where, "must be a table");
  }
  if (rt->get("steps") == nullptr) {
    return c.fail(rt, where, "missing 'steps'");
  }
  bool ok = forEachTable(c, *rt, "steps", where, [&](const toml::table& st, std::size_t index) {
    const std::string swhere = where + ", step " + std::to_string(index);
    WalkthroughStep step;
    const std::string* choose = nullptr;
    const std::string* answer = nullptr;
    if (!reqString(c, st, "choose", swhere, choose) || !optString(c, st, "answer", swhere, answer)) {
      return false;
    }
    step.choose = *choose;
    if (answer != nullptr) {
      step.hasAnswer = true;
      step.answer = *answer;
    }
    out.steps.push_back(std::move(step));
    return true;
  });
  const std::string* endScene = nullptr;
  if (!ok || !reqString(c, *rt, "end_scene", where, endScene)) {
    return false;
  }
  out.endScene = *endScene;
  ok = forEachString(c, *rt, "flags", where, [&](const toml::node&, const std::string& s) {
    out.flags.push_back(s);
    return true;
  });
  ok = ok && forEachString(c, *rt, "items", where, [&](const toml::node&, const std::string& s) {
    out.items.push_back(s);
    return true;
  });
  return ok;
}

}  // namespace tandem::detail

#include "loader.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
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

// Why `answer` can't be typed at a prompt with `maxLength`, or "" if it can:
// printable ASCII only, at most maxLength characters other than spaces and
// kMaxInputChars in all (spec, "Matching answers", "max_length").
std::string untypeableReason(const std::string& answer, std::size_t maxLength) {
  std::uint32_t cp = 0;
  if (findUntypeable(answer, cp)) {
    return "has " + codePointName(cp) +
           ", which can't be typed: answers are printable ASCII, and the only whitespace is the space";
  }
  if (answer.size() > kMaxInputChars) {
    return "is " + std::to_string(answer.size()) + " characters long; the input line holds " +
           std::to_string(kMaxInputChars);
  }
  if (nonSpaceLength(answer) > maxLength) {
    return "has " + std::to_string(nonSpaceLength(answer)) + " characters other than spaces; max_length is " +
           std::to_string(maxLength);
  }
  return "";
}

std::size_t countTomlValues(std::string_view s, std::size_t limit) {
  std::size_t count = 0;
  std::size_t i = 0;
  const std::size_t n = s.size();
  // Skips a run of `quote` characters starting at i; returns its length.
  auto run = [&](char quote) {
    std::size_t k = 0;
    while (i + k < n && s[i + k] == quote) {
      ++k;
    }
    return k;
  };
  while (i < n && count <= limit) {
    const char c = s[i];
    if (c == '#') {
      while (i < n && s[i] != '\n') {
        ++i;
      }
    } else if (c == '"' || c == '\'') {
      const bool basic = c == '"';
      const std::size_t opening = run(c);
      if (opening >= 3) {
        // Multi-line: ends at the next run of three or more quotes (up to
        // two of which may be content). Backslash escapes in basic strings.
        i += 3;
        while (i < n) {
          if (basic && s[i] == '\\') {
            i += 2;
          } else if (s[i] == c) {
            const std::size_t k = run(c);
            i += k;
            if (k >= 3) {
              break;
            }
          } else {
            ++i;
          }
        }
      } else if (opening == 2) {
        i += 2;  // an empty string
      } else {
        // Single-line: ends at the closing quote or, as an error, the line.
        ++i;
        while (i < n && s[i] != c && s[i] != '\n') {
          i += basic && s[i] == '\\' ? 2 : 1;
        }
        ++i;
      }
    } else {
      if (c == '=' || c == '[' || c == '{' || c == ',') {
        ++count;
      }
      ++i;
    }
  }
  return count;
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

using Keys = std::initializer_list<std::string_view>;

// The keys each table may have (docs/content-format.md). Anything else is an
// error: a typo such as `show-if` would otherwise silently remove a lock.
constexpr Keys kAdventureKeys = {"format", "id", "title", "text_speed", "roles"};
constexpr Keys kRoleEntryKeys = {"id", "name", "description", "start", "file"};
constexpr Keys kRoleFileKeys = {"items", "scenes"};
constexpr Keys kItemKeys = {"name", "description"};
// `image` is reserved for illustrated scenes and ignored for now.
constexpr Keys kSceneKeys = {"title", "text", "ending", "details", "actions", "image"};
constexpr Keys kDetailKeys = {"show_if", "text"};
constexpr Keys kActionKeys = {"label", "show_if", "text", "clear", "set", "take", "give", "goto",
                              "prompt", "answers", "max_length", "wrong_text", "clue", "derived_from"};
constexpr Keys kWalkthroughKeys = {"roles"};
constexpr Keys kWalkthroughRoleKeys = {"steps", "end_scene", "flags", "items"};
constexpr Keys kStepKeys = {"choose", "answer", "wrong", "hidden"};

std::string quotedText(std::string_view s) {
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
bool readAndParse(Storage& storage, Ctx& c, std::size_t limit, std::size_t maxValues, const char* kind,
                  std::optional<toml::parse_result>& out, ReadResult::Status* status = nullptr) {
  ReadResult text = storage.read(c.file(), limit);
  if (status != nullptr) {
    *status = text.status;
  }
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
  // Bound the parse tree before building it (see kMaxRoleValues).
  if (countTomlValues(text.data, maxValues) > maxValues) {
    return c.fail(nullptr, "",
                  "the file has more than " + std::to_string(maxValues) +
                      " keys, tables and values, the limit for " + kind);
  }
  out.emplace(toml::parse(std::string_view(text.data)));
  if (!*out) {
    const toml::parse_error& e = out->error();
    return c.failAtLine(e.source().begin.line, "", "not valid TOML: " + std::string(e.description()));
  }
  return true;
}

// Edit distance, for "did you mean" hints on short keys.
std::size_t distance(std::string_view a, std::string_view b) {
  std::vector<std::size_t> row(b.size() + 1);
  for (std::size_t j = 0; j <= b.size(); ++j) {
    row[j] = j;
  }
  for (std::size_t i = 1; i <= a.size(); ++i) {
    std::size_t diagonal = row[0];
    row[0] = i;
    for (std::size_t j = 1; j <= b.size(); ++j) {
      const std::size_t above = row[j];
      row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0u : 1u)});
      diagonal = above;
    }
  }
  return row[b.size()];
}

// The entries of a table in file order. toml++ keeps tables sorted by key,
// but authors order scenes and items deliberately (the inventory shows items
// in file order), and errors should name the first problem in the file.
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

bool onlyKnownKeys(Ctx& c, const toml::table& t, const std::string& where, Keys known) {
  for (const auto& [key, node] : inFileOrder(t)) {
    const std::string_view name = key->str();
    if (std::find(known.begin(), known.end(), name) != known.end()) {
      continue;
    }
    std::string problem = "unknown key " + quotedText(name);
    std::string_view best;
    std::size_t bestDistance = 3;
    for (std::string_view k : known) {
      const std::size_t d = distance(name, k);
      if (d < bestDistance && d < k.size()) {
        bestDistance = d;
        best = k;
      }
    }
    if (!best.empty()) {
      problem += " (did you mean " + quotedText(best) + "?)";
    }
    return c.fail(node, where, problem);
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
    return c.fail(n, where, quotedText(key) + " must be a string");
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
    return c.fail(&t, where, "missing " + quotedText(key));
  }
  return true;
}

enum class Shape { OneLine, Paragraphs };

constexpr std::size_t kNoLimit = 0;

// A display string, normalized, checked against its length limit (counted
// on the normalized text, as the spec says).
bool checkText(Ctx& c, const toml::node* at, std::string_view key, const std::string& where, std::size_t maxChars,
               const std::string& text) {
  if (maxChars != kNoLimit && text.size() > maxChars) {
    return c.fail(at, where,
                  quotedText(key) + " is " + std::to_string(text.size()) + " characters long; the limit is " +
                      std::to_string(maxChars));
  }
  return true;
}

// A required display string: normalized, not blank, within its limit.
bool reqText(Ctx& c, const toml::table& t, std::string_view key, const std::string& where, Shape shape,
             std::size_t maxChars, std::string& out) {
  const std::string* raw = nullptr;
  if (!reqString(c, t, key, where, raw)) {
    return false;
  }
  out = shape == Shape::OneLine ? normalizeLine(*raw) : normalizeText(*raw);
  if (out.empty()) {
    return c.fail(t.get(key), where, quotedText(key) + " is empty");
  }
  return checkText(c, t.get(key), key, where, maxChars, out);
}

bool reqIdentifier(Ctx& c, const toml::table& t, std::string_view key, const std::string& where,
                   std::string& out) {
  const std::string* raw = nullptr;
  if (!reqString(c, t, key, where, raw)) {
    return false;
  }
  if (!isIdentifier(*raw)) {
    return c.fail(t.get(key), where, quotedText(key) + " " + quotedText(*raw) + " must match [a-z][a-z0-9_]*");
  }
  out = *raw;
  return true;
}

// An identifier that names save files: the adventure's id and each role's.
bool reqSaveId(Ctx& c, const toml::table& t, const std::string& where, std::string& out) {
  std::string id;
  if (!reqIdentifier(c, t, "id", where, id)) {
    return false;
  }
  if (id.size() > kMaxSaveIdChars) {
    return c.fail(t.get("id"), where,
                  "'id' is " + std::to_string(id.size()) + " characters long; at most " +
                      std::to_string(kMaxSaveIdChars) + ", because the saves are kept under it");
  }
  out = std::move(id);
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
    return c.fail(n, where, quotedText(key) + " must be an array of strings");
  }
  for (const toml::node& el : *arr) {
    if (!el.is_string()) {
      return c.fail(&el, where, quotedText(key) + " must be an array of strings");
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
    return c.fail(n, where, quotedText(key) + " must be an array of tables");
  }
  std::size_t index = 0;
  for (const toml::node& el : *arr) {
    ++index;
    const toml::table* tbl = el.as_table();
    if (tbl == nullptr) {
      return c.fail(&el, where, quotedText(key) + " must be an array of tables");
    }
    if (!fn(*tbl, index)) {
      return false;
    }
  }
  return true;
}

std::size_t arraySize(const toml::table& t, std::string_view key) {
  const toml::node* n = t.get(key);
  return n != nullptr && n->is_array() ? n->as_array()->size() : 0;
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
  out.reserve(arraySize(t, "show_if"));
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
        return c.fail(&n, where, "show_if " + quotedText(raw) + ": there is no item " + quotedText(s) + " in this file");
      }
      cond.kind = Condition::Kind::Item;
      cond.index = static_cast<std::uint16_t>(item);
    } else {
      if (!isIdentifier(s)) {
        return c.fail(&n, where,
                      "show_if " + quotedText(raw) + " is not a condition (use flag, !flag, has:item or !has:item)");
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
  out.reserve(arraySize(t, key));
  return forEachString(c, t, key, where, [&](const toml::node& n, const std::string& name) {
    if (!isIdentifier(name)) {
      return c.fail(&n, where, quotedText(key) + ": flag " + quotedText(name) + " must match [a-z][a-z0-9_]*");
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
  out.reserve(arraySize(t, key));
  return forEachString(c, t, key, where, [&](const toml::node& n, const std::string& id) {
    const int item = role.findItem(id);
    if (item < 0) {
      return c.fail(&n, where, quotedText(key) + ": there is no item " + quotedText(id) + " in this file");
    }
    out.push_back(static_cast<std::uint16_t>(item));
    return true;
  });
}

// "<role>:<scene>" or "<role>:item:<item>": a `clue` or one `derived_from`
// entry (`key`). The engine reads only this role's file, so it checks the
// shape and that the role exists; the validator, which reads every file,
// checks that the scene or item exists and, for `clue` only, shows the
// answer. Neither key changes how the game plays.
bool checkReference(Ctx& c, const toml::node& at, std::string_view key, const std::string& where,
                    std::string_view s, const Adventure& adventure) {
  const std::size_t colon = s.find(':');
  const std::string_view roleId = s.substr(0, colon == std::string_view::npos ? 0 : colon);
  std::string_view target = colon == std::string_view::npos ? std::string_view() : s.substr(colon + 1);
  if (target.substr(0, 5) == "item:") {
    target.remove_prefix(5);
  }
  if (!isIdentifier(roleId) || !isIdentifier(target)) {
    return c.fail(&at, where,
                  quotedText(key) + " " + quotedText(s) +
                      " must look like \"<role>:<scene>\" or \"<role>:item:<item>\"");
  }
  if (adventure.findRole(roleId) < 0) {
    return c.fail(&at, where, quotedText(key) + " " + quotedText(s) + " names an unknown role");
  }
  return true;
}

bool checkClue(Ctx& c, const toml::table& t, const std::string& where, const Adventure& adventure) {
  const std::string* clue = nullptr;
  if (!optString(c, t, "clue", where, clue)) {
    return false;
  }
  return clue == nullptr || checkReference(c, *t.get("clue"), "clue", where, *clue, adventure);
}

// The places the players combine to work the answer out (spec, "Derived
// answers"). Only their shape and roles can be checked here; nothing can
// check the players' reasoning.
bool checkDerivedFrom(Ctx& c, const toml::table& t, const std::string& where, const Adventure& adventure) {
  const toml::node* n = t.get("derived_from");
  if (n == nullptr) {
    return true;
  }
  // A literal clue and a derived answer say different things about the same
  // prompt; by key, whatever the values, as the validator does.
  if (t.get("clue") != nullptr) {
    return c.fail(n, where, "use either 'clue' or 'derived_from', not both");
  }
  const toml::array* arr = n->as_array();
  if (arr == nullptr || arr->empty()) {
    return c.fail(n, where, "'derived_from' must be a non-empty array of strings");
  }
  for (const toml::node& el : *arr) {
    if (!el.is_string()) {
      return c.fail(&el, where, "'derived_from' must be a non-empty array of strings");
    }
    if (!checkReference(c, el, "derived_from", where, el.as_string()->get(), adventure)) {
      return false;
    }
  }
  return true;
}

bool parsePrompt(Ctx& c, const toml::table& t, const std::string& where, const Adventure& adventure,
                 const std::string& rawPrompt, Action& a) {
  a.isPrompt = true;
  a.prompt = normalizeText(rawPrompt);
  if (a.prompt.empty()) {
    return c.fail(t.get("prompt"), where, "'prompt' is empty");
  }
  if (!checkText(c, t.get("prompt"), "prompt", where, kMaxPromptChars, a.prompt)) {
    return false;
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
  a.answers.reserve(arr->size());
  for (const toml::node& el : *arr) {
    if (!el.is_string()) {
      return c.fail(&el, where, "'answers' must be a non-empty array of strings");
    }
    const std::string& raw = el.as_string()->get();
    // No typographic conversion for answers: the player has to be able to
    // type them. An answer that can't be typed makes the puzzle unwinnable.
    const std::string why = untypeableReason(raw, a.maxLength);
    if (!why.empty()) {
      return c.fail(&el, where, "answer " + quotedText(raw) + " " + why);
    }
    std::string normalized = normalizeAnswer(raw);
    if (normalized.empty()) {
      return c.fail(&el, where, "an answer is empty");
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
  return checkClue(c, t, where, adventure) && checkDerivedFrom(c, t, where, adventure);
}

bool parseAction(Ctx& c, const toml::table& t, const std::string& where, const Adventure& adventure,
                 RoleContent& role, Action& a) {
  if (!onlyKnownKeys(c, t, where, kActionKeys) ||
      !reqText(c, t, "label", where, Shape::OneLine, kMaxLabelChars, a.label)) {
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
      return c.fail(t.get("goto"), where, "'goto' " + quotedText(*target) + " is not a scene in this file");
    }
  }
  const std::string* prompt = nullptr;
  if (!optString(c, t, "prompt", where, prompt)) {
    return false;
  }
  if (prompt != nullptr) {
    return parsePrompt(c, t, where, adventure, *prompt, a);
  }
  // max_length, wrong_text, clue and derived_from without a prompt mean
  // nothing; the validator warns about them and the engine ignores them.
  // Answers without a prompt would be silently dead, so they are an error on
  // both sides.
  if (t.get("answers") != nullptr) {
    return c.fail(t.get("answers"), where, "'answers' needs a 'prompt'");
  }
  return true;
}

bool parseScene(Ctx& c, const toml::table& t, const Adventure& adventure, RoleContent& role, Scene& scene) {
  const std::string where = "scene " + quotedText(scene.id);
  if (!onlyKnownKeys(c, t, where, kSceneKeys) ||
      !reqText(c, t, "title", where, Shape::OneLine, kMaxTitleChars, scene.title) ||
      !reqText(c, t, "text", where, Shape::Paragraphs, kNoLimit, scene.text)) {
    return false;
  }
  if (const toml::node* n = t.get("ending")) {
    if (!n->is_boolean()) {
      return c.fail(n, where, "'ending' must be true or false");
    }
    scene.ending = n->as_boolean()->get();
  }
  scene.details.reserve(arraySize(t, "details"));
  bool ok = forEachTable(c, t, "details", where, [&](const toml::table& dt, std::size_t index) {
    const std::string dwhere = where + ", details " + std::to_string(index);
    Detail d;
    if (!onlyKnownKeys(c, dt, dwhere, kDetailKeys) || !parseConditions(c, dt, dwhere, role, d.showIf) ||
        !reqText(c, dt, "text", dwhere, Shape::Paragraphs, kNoLimit, d.text)) {
      return false;
    }
    scene.details.push_back(std::move(d));
    return true;
  });
  if (!ok) {
    return false;
  }
  scene.actions.reserve(arraySize(t, "actions"));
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
  if (!readAndParse(storage, c, kMaxAdventureFileBytes, kMaxAdventureValues, "adventure.toml", parsed)) {
    return false;
  }
  const toml::table& root = parsed->table();

  // An id that parses is kept even if the file fails further down: the
  // library still counts it in its duplicate check, so a twin that fails
  // validation can't free its id for the other (docs/architecture.md,
  // "Adventure library").
  if (const toml::node* id = root.get("id"); id != nullptr && id->is_string()) {
    const std::string& raw = id->as_string()->get();
    if (isIdentifier(raw) && raw.size() <= kMaxSaveIdChars) {
      out.id = raw;
    }
  }

  // The version comes first: content of an unknown version may be laid out
  // differently, so nothing else in it is meaningful.
  const toml::node* format = root.get("format");
  if (format == nullptr) {
    return c.fail(nullptr, "", "missing 'format'");
  }
  if (!format->is_integer()) {
    return c.fail(format, "", "'format' must be an integer, such as 1 (not 1.0 or \"1\")");
  }
  if (format->as_integer()->get() != kSupportedFormat) {
    return c.fail(format, "",
                  "unsupported format " + std::to_string(format->as_integer()->get()) + " (this engine reads format " +
                      std::to_string(kSupportedFormat) + ")");
  }
  if (!onlyKnownKeys(c, root, "", kAdventureKeys)) {
    return false;
  }

  if (!reqSaveId(c, root, "", out.id) ||
      !reqText(c, root, "title", "", Shape::OneLine, kMaxTitleChars, out.title)) {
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
  out.roles.reserve(arr->size());
  std::size_t index = 0;
  for (const toml::node& el : *arr) {
    ++index;
    const toml::table* rt = el.as_table();
    if (rt == nullptr) {
      return c.fail(&el, "", "'roles' must be one or more [[roles]] tables");
    }
    RoleInfo info;
    if (!reqSaveId(c, *rt, "role " + std::to_string(index), info.id)) {
      return false;
    }
    const std::string where = "role " + quotedText(info.id);
    if (out.findRole(info.id) >= 0) {
      return c.fail(rt->get("id"), where, "another role has the same id");
    }
    const std::string* file = nullptr;
    if (!onlyKnownKeys(c, *rt, where, kRoleEntryKeys) ||
        !reqText(c, *rt, "name", where, Shape::OneLine, kMaxRoleNameChars, info.name) ||
        !reqText(c, *rt, "description", where, Shape::Paragraphs, kMaxRoleDescriptionChars, info.description) ||
        !reqIdentifier(c, *rt, "start", where, info.start) || !reqString(c, *rt, "file", where, file)) {
      return false;
    }
    if (!isPlainFileName(*file)) {
      return c.fail(rt->get("file"), where, "'file' " + quotedText(*file) + " must be a file name next to adventure.toml");
    }
    info.file = *file;
    out.roles.push_back(std::move(info));
  }
  return true;
}

bool loadRole(Storage& storage, const Adventure& adventure, const RoleInfo& info, RoleContent& out,
              std::string& error) {
  return loadRole(storage, adventure, info, out, error, RoleLimits{});
}

bool loadRole(Storage& storage, const Adventure& adventure, const RoleInfo& info, RoleContent& out,
              std::string& error, const RoleLimits& limits) {
  out = RoleContent{};
  Ctx c(contentPath(adventure.dir, info.file), error);
  std::optional<toml::parse_result> parsed;
  if (!readAndParse(storage, c, limits.maxBytes, limits.maxValues, "a role file", parsed)) {
    return false;
  }
  const toml::table& root = parsed->table();
  if (!onlyKnownKeys(c, root, "", kRoleFileKeys)) {
    return false;
  }

  if (const toml::node* items = root.get("items")) {
    const toml::table* tbl = items->as_table();
    if (tbl == nullptr) {
      return c.fail(items, "", "'items' must be a table of items ([items.<id>])");
    }
    out.items.reserve(tbl->size());
    for (const auto& [key, node] : inFileOrder(*tbl)) {
      const std::string where = "item " + quotedText(key->str());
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
      if (!onlyKnownKeys(c, *it, where, kItemKeys) ||
          !reqText(c, *it, "name", where, Shape::OneLine, kMaxItemNameChars, item.name) ||
          !reqText(c, *it, "description", where, Shape::Paragraphs, kNoLimit, item.description)) {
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
  out.scenes.reserve(entries.size());
  // All ids first, so a goto can name a scene further down the file.
  for (const auto& [key, node] : entries) {
    if (!isIdentifier(key->str())) {
      return c.fail(node, "scene " + quotedText(key->str()), "scene ids must match [a-z][a-z0-9_]*");
    }
    if (!node->is_table()) {
      return c.fail(node, "scene " + quotedText(key->str()), "a scene must be a table");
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
                  "role " + quotedText(info.id) + " starts in scene " + quotedText(info.start) +
                      " (adventure.toml), which is not in this file");
  }
  out.start = static_cast<std::uint16_t>(start);
  return true;
}

WalkthroughLoad loadWalkthrough(Storage& storage, const std::string& dir, const std::string& roleId,
                                WalkthroughSpec& out, std::string& error) {
  out = WalkthroughSpec{};
  Ctx c(contentPath(dir, "walkthrough.toml"), error);
  std::optional<toml::parse_result> parsed;
  ReadResult::Status status = ReadResult::Status::Failed;
  if (!readAndParse(storage, c, kMaxWalkthroughFileBytes, kMaxWalkthroughValues, "walkthrough.toml", parsed,
                    &status)) {
    // The walkthrough is optional: no file means nothing to run.
    return status == ReadResult::Status::Missing ? WalkthroughLoad::Skipped : WalkthroughLoad::Failed;
  }
  const toml::table& root = parsed->table();
  if (!onlyKnownKeys(c, root, "", kWalkthroughKeys)) {
    return WalkthroughLoad::Failed;
  }
  const toml::node* roles = root.get("roles");
  if (roles == nullptr || !roles->is_table()) {
    c.fail(roles, "", "missing [roles.<id>] tables");
    return WalkthroughLoad::Failed;
  }
  const toml::node* node = roles->as_table()->get(roleId);
  if (node == nullptr) {
    c.fail(nullptr, "", "no section for role " + quotedText(roleId));
    return WalkthroughLoad::Skipped;
  }
  const toml::table* rt = node->as_table();
  const std::string where = "role " + quotedText(roleId);
  if (rt == nullptr) {
    c.fail(node, where, "must be a table");
    return WalkthroughLoad::Failed;
  }
  if (!onlyKnownKeys(c, *rt, where, kWalkthroughRoleKeys)) {
    return WalkthroughLoad::Failed;
  }
  if (rt->get("steps") == nullptr) {
    c.fail(rt, where, "missing 'steps'");
    return WalkthroughLoad::Failed;
  }
  out.steps.reserve(arraySize(*rt, "steps"));
  bool ok = forEachTable(c, *rt, "steps", where, [&](const toml::table& st, std::size_t index) {
    const std::string swhere = where + ", step " + std::to_string(index);
    WalkthroughStep step;
    const std::string* choose = nullptr;
    const std::string* hidden = nullptr;
    const std::string* answer = nullptr;
    if (!onlyKnownKeys(c, st, swhere, kStepKeys) || !optString(c, st, "choose", swhere, choose) ||
        !optString(c, st, "hidden", swhere, hidden) || !optString(c, st, "answer", swhere, answer)) {
      return false;
    }
    if ((choose == nullptr) == (hidden == nullptr)) {
      return c.fail(&st, swhere, "a step has either 'choose' or 'hidden'");
    }
    if (const toml::node* wrong = st.get("wrong")) {
      if (!wrong->is_boolean()) {
        return c.fail(wrong, swhere, "'wrong' must be true or false");
      }
      step.wrong = wrong->as_boolean()->get();
    }
    if (hidden != nullptr && (answer != nullptr || st.get("wrong") != nullptr)) {
      return c.fail(&st, swhere, "a 'hidden' step takes no 'answer' or 'wrong'");
    }
    if (st.get("wrong") != nullptr && answer == nullptr) {
      return c.fail(&st, swhere, "'wrong' needs an 'answer'");
    }
    step.hidden = hidden != nullptr;
    step.label = hidden != nullptr ? *hidden : *choose;
    if (answer != nullptr) {
      step.hasAnswer = true;
      step.answer = *answer;
    }
    out.steps.push_back(std::move(step));
    return true;
  });
  const std::string* endScene = nullptr;
  if (!ok || !reqString(c, *rt, "end_scene", where, endScene)) {
    return WalkthroughLoad::Failed;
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
  return ok ? WalkthroughLoad::Loaded : WalkthroughLoad::Failed;
}

}  // namespace tandem::detail

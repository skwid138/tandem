#include "key_script.hpp"

#include <cstdio>
#include <limits>

namespace tandem::host {

namespace {

struct NamedKey {
  const char* name;
  Key key;
};

constexpr NamedKey kNamedKeys[] = {
    {"enter", Key::Enter}, {"esc", Key::Escape}, {"escape", Key::Escape},  {"up", Key::Up},
    {"down", Key::Down},   {"left", Key::Left},  {"right", Key::Right},    {"tab", Key::Tab},
    {"bksp", Key::Backspace}, {"backspace", Key::Backspace},
};

constexpr std::string_view kTypePrefix = "type:";
constexpr std::string_view kWaitPrefix = "wait:";

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }
bool isPrintable(char c) { return c >= 0x20 && c <= 0x7E; }

std::string at(int line, int column, const std::string& problem) {
  return "line " + std::to_string(line) + ", column " + std::to_string(column) + ": " + problem;
}

struct Word {
  std::string text;
  int line = 1;
  int column = 1;
};

// Splits the script into words, resolving quotes and escapes. Returns false
// and sets `error` on a malformed quote.
bool splitWords(std::string_view text, std::vector<Word>& words, std::string& error) {
  std::size_t i = 0;
  int line = 1;
  int column = 1;
  auto advance = [&]() {
    if (text[i] == '\n') {
      ++line;
      column = 1;
    } else {
      ++column;
    }
    ++i;
  };

  while (i < text.size()) {
    if (isSpace(text[i])) {
      advance();
      continue;
    }
    if (text[i] == '#') {
      while (i < text.size() && text[i] != '\n') {
        advance();
      }
      continue;
    }
    Word word;
    word.line = line;
    word.column = column;
    while (i < text.size() && !isSpace(text[i])) {
      if (text[i] != '"') {
        word.text += text[i];
        advance();
        continue;
      }
      const int quoteLine = line;
      const int quoteColumn = column;
      advance();
      bool closed = false;
      while (i < text.size()) {
        const char c = text[i];
        if (c == '"') {
          advance();
          closed = true;
          break;
        }
        if (c == '\\') {
          if (i + 1 < text.size() && (text[i + 1] == '"' || text[i + 1] == '\\')) {
            advance();
            word.text += text[i];
            advance();
            continue;
          }
          error = at(line, column, "unknown escape in quotes (only \\\" and \\\\ exist)");
          return false;
        }
        word.text += c;
        advance();
      }
      if (!closed) {
        error = at(quoteLine, quoteColumn, "unterminated quote");
        return false;
      }
    }
    words.push_back(std::move(word));
  }
  return true;
}

bool parseWait(std::string_view digits, std::uint32_t& ms) {
  if (digits.empty()) {
    return false;
  }
  std::uint64_t value = 0;
  for (const char c : digits) {
    if (c < '0' || c > '9') {
      return false;
    }
    value = value * 10 + static_cast<std::uint64_t>(c - '0');
    if (value > std::numeric_limits<std::uint32_t>::max()) {
      return false;
    }
  }
  ms = static_cast<std::uint32_t>(value);
  return true;
}

// Appends the steps for one word. Returns false and sets `error` if the word
// means nothing.
bool interpret(const Word& word, std::vector<ScriptStep>& steps, std::string& error) {
  const std::string_view w = word.text;
  for (const auto& named : kNamedKeys) {
    if (w == named.name) {
      steps.push_back(ScriptStep{ScriptStep::Kind::Key, namedKey(named.key), 0});
      return true;
    }
  }
  if (w == "space") {
    steps.push_back(ScriptStep{ScriptStep::Kind::Key, characterKey(' '), 0});
    return true;
  }
  if (w.substr(0, kTypePrefix.size()) == kTypePrefix) {
    const std::string_view typed = w.substr(kTypePrefix.size());
    if (typed.empty()) {
      error = at(word.line, word.column, "type: needs text to type");
      return false;
    }
    for (const char c : typed) {
      if (!isPrintable(c)) {
        char hex[8];
        std::snprintf(hex, sizeof hex, "0x%02X", static_cast<unsigned>(static_cast<unsigned char>(c)));
        error = at(word.line, word.column,
                   std::string("type: character ") + hex + " is not printable ASCII (0x20..0x7E)");
        return false;
      }
      steps.push_back(ScriptStep{ScriptStep::Kind::Key, characterKey(c), 0});
    }
    return true;
  }
  if (w.substr(0, kWaitPrefix.size()) == kWaitPrefix) {
    std::uint32_t ms = 0;
    if (!parseWait(w.substr(kWaitPrefix.size()), ms)) {
      error = at(word.line, word.column,
                 "wait: needs a whole number of milliseconds, 0..4294967295, not '" + word.text + "'");
      return false;
    }
    ScriptStep step;
    step.kind = ScriptStep::Kind::Wait;
    step.waitMs = ms;
    steps.push_back(step);
    return true;
  }
  error = at(word.line, word.column,
             "unknown word '" + word.text +
                 "' (expected enter, esc, up, down, left, right, tab, bksp, space, type:<text> or wait:<ms>)");
  return false;
}

}  // namespace

KeyScriptResult parseKeyScript(std::string_view text) {
  KeyScriptResult result;
  std::vector<Word> words;
  if (!splitWords(text, words, result.error)) {
    return result;
  }
  for (const auto& word : words) {
    if (!interpret(word, result.steps, result.error)) {
      result.steps.clear();
      return result;
    }
  }
  result.ok = true;
  return result;
}

std::string describeStep(const ScriptStep& step) {
  if (step.kind == ScriptStep::Kind::Wait) {
    return "wait:" + std::to_string(step.waitMs);
  }
  switch (step.key.key) {
    case Key::Character:
      if (step.key.ch == ' ') {
        return "type:\" \"";
      }
      if (step.key.ch == '"') {
        return "type:\"\\\"\"";
      }
      return std::string("type:") + step.key.ch;
    case Key::Enter:
      return "enter";
    case Key::Backspace:
      return "bksp";
    case Key::Escape:
      return "esc";
    case Key::Tab:
      return "tab";
    case Key::Up:
      return "up";
    case Key::Down:
      return "down";
    case Key::Left:
      return "left";
    case Key::Right:
      return "right";
  }
  return "?";
}

}  // namespace tandem::host

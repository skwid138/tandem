#include "test_protocol.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "tca8418.hpp"

namespace tandem::cardputer::testhooks {

// ---- hashes ----------------------------------------------------------------

std::uint64_t fnv1a64(const void* data, std::size_t size, std::uint64_t hash) {
  const auto* p = static_cast<const std::uint8_t*>(data);
  for (std::size_t i = 0; i < size; ++i) {
    hash ^= p[i];
    hash *= 0x100000001b3ull;
  }
  return hash;
}

std::uint64_t frameHash(const std::uint16_t* pixels, std::size_t count) {
  std::uint64_t hash = kFnvOffset;
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint8_t bytes[2] = {static_cast<std::uint8_t>(pixels[i] & 0xFFu),
                                   static_cast<std::uint8_t>(pixels[i] >> 8)};
    hash = fnv1a64(bytes, 2, hash);
  }
  return hash;
}

// ---- text in device lines ----------------------------------------------------

namespace {

// One input byte as it appears in a device line: its length, and its bytes
// in `piece` (at most 4).
std::size_t escapePiece(unsigned char c, bool spaces, char* piece) {
  static constexpr char kHex[] = "0123456789abcdef";
  if (c == '\\') {
    piece[0] = '\\';
    piece[1] = '\\';
    return 2;
  }
  if (c < 0x20 || c > 0x7E || c == '[' || (spaces && (c == ' ' || c == '='))) {
    piece[0] = '\\';
    piece[1] = 'x';
    piece[2] = kHex[c >> 4];
    piece[3] = kHex[c & 0x0F];
    return 4;
  }
  piece[0] = static_cast<char>(c);
  return 1;
}

}  // namespace

std::size_t escapeInto(std::string_view in, bool spaces, char* out, std::size_t cap) {
  char piece[4];
  std::size_t total = 0;
  for (const char c : in) {
    total += escapePiece(static_cast<unsigned char>(c), spaces, piece);
  }
  // All of it if it fits; otherwise whole pieces, then the cut marker.
  const std::size_t limit = total <= cap ? cap : (cap >= 2 ? cap - 2 : 0);
  if (total > cap && cap < 2) {
    return 0;
  }
  std::size_t n = 0;
  for (const char c : in) {
    const std::size_t len = escapePiece(static_cast<unsigned char>(c), spaces, piece);
    if (n + len > limit) {
      break;
    }
    std::memcpy(out + n, piece, len);
    n += len;
  }
  if (total > cap) {
    out[n++] = '\\';
    out[n++] = '~';
  }
  return n;
}

// ---- framing -------------------------------------------------------------------

void LineFramer::feed(std::uint8_t byte, std::uint32_t nowMs) {
  const bool lineEnd = byte == '\r' || byte == '\n';
  const bool afterGap = haveByte_ && nowMs - lastByteMs_ >= kStaleMs;
  lastByteMs_ = nowMs;
  haveByte_ = true;
  switch (state_) {
    case State::AfterCr:
      if (byte == '\n') {
        state_ = State::LineStart;  // the LF of a command's CR LF
        return;
      }
      [[fallthrough]];
    case State::LineStart:
      if (byte == '@') {
        state_ = State::Command;
        len_ = 0;
        overflow_ = false;
        current_[len_++] = '@';
        return;
      }
      ++asks_;
      state_ = lineEnd ? State::LineStart : State::Other;
      return;
    case State::Other:
      ++asks_;
      if (lineEnd) {
        state_ = State::LineStart;
      }
      return;
    case State::Command:
      if (byte == '@' && afterGap) {
        // The unfinished line is stale: a host gave up on it. This '@'
        // starts the next command line.
        ++stale_;
        len_ = 0;
        overflow_ = false;
        current_[len_++] = '@';
        return;
      }
      if (lineEnd) {
        endCommand();
        state_ = byte == '\r' ? State::AfterCr : State::LineStart;
        return;
      }
      if (len_ < kMaxLine) {
        current_[len_++] = static_cast<char>(byte);
      } else {
        overflow_ = true;
      }
      return;
  }
}

void LineFramer::endCommand() {
  if (overflow_) {
    ++overlong_;
    return;
  }
  if (count_ == kQueue) {
    ++busy_;
    return;
  }
  const int slot = (head_ + count_) % kQueue;
  std::memcpy(lines_[slot], current_, len_);
  lens_[slot] = len_;
  ++count_;
}

bool LineFramer::takeAsk() {
  if (asks_ == 0) {
    return false;
  }
  --asks_;
  return true;
}

bool LineFramer::popLine(char* out, std::size_t& len) {
  if (count_ == 0) {
    return false;
  }
  len = lens_[head_];
  std::memcpy(out, lines_[head_], len);
  head_ = (head_ + 1) % kQueue;
  --count_;
  return true;
}

std::uint32_t LineFramer::takeOverlong() {
  const std::uint32_t n = overlong_;
  overlong_ = 0;
  return n;
}

std::uint32_t LineFramer::takeBusy() {
  const std::uint32_t n = busy_;
  busy_ = 0;
  return n;
}

std::uint32_t LineFramer::takeStale() {
  const std::uint32_t n = stale_;
  stale_ = 0;
  return n;
}

// ---- commands ------------------------------------------------------------------

namespace {

constexpr std::string_view kPrefix = "@tandem";

bool isDigits(std::string_view s) {
  if (s.empty()) {
    return false;
  }
  for (const char c : s) {
    if (c < '0' || c > '9') {
      return false;
    }
  }
  return true;
}

// The next space-separated token from `s` at `at`, which moves past it.
std::string_view token(std::string_view s, std::size_t& at) {
  while (at < s.size() && s[at] == ' ') {
    ++at;
  }
  const std::size_t from = at;
  while (at < s.size() && s[at] != ' ') {
    ++at;
  }
  return s.substr(from, at - from);
}

bool parseHexByte(std::string_view t, std::uint8_t& out) {
  if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
    t.remove_prefix(2);
  }
  if (t.empty() || t.size() > 2) {
    return false;
  }
  unsigned value = 0;
  for (const char c : t) {
    unsigned digit = 0;
    if (c >= '0' && c <= '9') {
      digit = static_cast<unsigned>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      digit = static_cast<unsigned>(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'F') {
      digit = static_cast<unsigned>(c - 'A' + 10);
    } else {
      return false;
    }
    value = value * 16 + digit;
  }
  out = static_cast<std::uint8_t>(value);
  return true;
}

bool parseMs(std::string_view t, std::uint32_t& out) {
  if (!isDigits(t) || t.size() > 6) {
    return false;
  }
  std::uint32_t v = 0;
  for (const char c : t) {
    v = v * 10 + static_cast<std::uint32_t>(c - '0');
  }
  out = v;
  return true;
}

bool sameEvent(const KeyEvent& a, const KeyEvent& b) {
  return a.key == b.key && (a.key != Key::Character || a.ch == b.ch);
}

bool printable(char c) { return c >= 0x20 && c <= 0x7E; }

}  // namespace

ParseError parseCommand(std::string_view line, Command& out) {
  out = Command{};
  if (line.substr(0, kPrefix.size()) != kPrefix || (line.size() > kPrefix.size() && line[kPrefix.size()] != ' ')) {
    return ParseError::NotTandem;
  }
  std::size_t at = kPrefix.size();
  std::string_view first = token(line, at);
  if (!first.empty() && first[0] >= '0' && first[0] <= '9') {
    if (!isDigits(first) || first.size() > 8) {
      return ParseError::BadId;
    }
    std::memcpy(out.id, first.data(), first.size());
    out.id[first.size()] = '\0';
    first = token(line, at);
  }
  if (first.empty()) {
    return ParseError::NoVerb;
  }
  out.verb = first;
  // One space separates the verb from its arguments; the rest is kept as
  // it is, so `text` can type leading and repeated spaces.
  out.args = at < line.size() ? line.substr(at + 1) : std::string_view();
  return ParseError::None;
}

bool keyFromWord(std::string_view word, KeyEvent& out) {
  struct Name {
    std::string_view word;
    KeyEvent event;
  };
  // constexpr, so the table is constant data: no guard, no start-up code.
  static constexpr Name kNames[] = {
      {"enter", KeyEvent{Key::Enter, 0}},    {"esc", KeyEvent{Key::Escape, 0}},
      {"escape", KeyEvent{Key::Escape, 0}},  {"up", KeyEvent{Key::Up, 0}},
      {"down", KeyEvent{Key::Down, 0}},      {"left", KeyEvent{Key::Left, 0}},
      {"right", KeyEvent{Key::Right, 0}},    {"tab", KeyEvent{Key::Tab, 0}},
      {"bksp", KeyEvent{Key::Backspace, 0}}, {"backspace", KeyEvent{Key::Backspace, 0}},
      {"space", KeyEvent{Key::Character, ' '}},
  };
  for (const Name& n : kNames) {
    if (n.word == word) {
      out = n.event;
      return true;
    }
  }
  return false;
}

// ---- keys at the keyboard controller -----------------------------------------------

std::uint8_t rawEvent(int x, int y, bool pressed) {
  // decodeKeyEvent: key = row * 10 + column + 1, x = 2 * row + (column > 3),
  // y = column % 4. So row = x / 2 and column = y + 4 * (x % 2).
  const int row = x / 2;
  const int column = y + 4 * (x % 2);
  const int key = row * 10 + column + 1;
  return static_cast<std::uint8_t>(key | (pressed ? 0x80 : 0x00));
}

bool planKey(const KeyEvent& event, CodesAt codesAt, KeyPlan& out) {
  // The modifiers' own keys, found in the table like any other.
  int shiftX = -1, shiftY = -1, fnX = -1, fnY = -1;
  for (int y = 0; y < kGridRows; ++y) {
    for (int x = 0; x < kGridColumns; ++x) {
      const KeyCodes c = codesAt(x, y);
      if (c.base == m5key::kShift && shiftX < 0) {
        shiftX = x;
        shiftY = y;
      } else if (c.base == m5key::kFn && fnX < 0) {
        fnX = x;
        fnY = y;
      }
    }
  }
  // Alone first, then with Shift, then with Fn: the first key that makes
  // the translator produce `event` is the one a person would press.
  for (int modifier = 0; modifier < 3; ++modifier) {
    const int mx = modifier == 1 ? shiftX : fnX;
    const int my = modifier == 1 ? shiftY : fnY;
    if (modifier != 0 && mx < 0) {
      continue;
    }
    for (int y = 0; y < kGridRows; ++y) {
      for (int x = 0; x < kGridColumns; ++x) {
        if (modifier != 0 && x == mx && y == my) {
          continue;
        }
        KeyTranslator translator;
        if (modifier != 0) {
          translator.press(static_cast<std::uint8_t>(my * kGridColumns + mx), codesAt(mx, my), 0);
        }
        const auto produced = translator.press(static_cast<std::uint8_t>(y * kGridColumns + x), codesAt(x, y), 0);
        if (!produced || !sameEvent(*produced, event)) {
          continue;
        }
        out = KeyPlan{};
        if (modifier != 0) {
          out.raw[out.count++] = rawEvent(mx, my, true);
        }
        out.raw[out.count++] = rawEvent(x, y, true);
        out.raw[out.count++] = rawEvent(x, y, false);
        if (modifier != 0) {
          out.raw[out.count++] = rawEvent(mx, my, false);
        }
        return true;
      }
    }
  }
  return false;
}

// ---- frame dump ------------------------------------------------------------------

namespace {

constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::size_t base64(const std::uint8_t* in, std::size_t n, char* out) {
  std::size_t o = 0;
  for (std::size_t i = 0; i < n; i += 3) {
    const std::uint32_t b0 = in[i];
    const std::uint32_t b1 = i + 1 < n ? in[i + 1] : 0;
    const std::uint32_t b2 = i + 2 < n ? in[i + 2] : 0;
    const std::uint32_t v = (b0 << 16) | (b1 << 8) | b2;
    out[o++] = kBase64[(v >> 18) & 63];
    out[o++] = kBase64[(v >> 12) & 63];
    out[o++] = i + 1 < n ? kBase64[(v >> 6) & 63] : '=';
    out[o++] = i + 2 < n ? kBase64[v & 63] : '=';
  }
  return o;
}

}  // namespace

void FrameEncoder::start(const std::uint16_t* pixels, std::size_t count) {
  pixels_ = pixels;
  count_ = count;
  pos_ = 0;
  encoded_ = 0;
  pendingLen_ = 0;
}

void FrameEncoder::encodePacket() {
  auto put = [this](std::uint16_t px) {
    pending_[pendingLen_++] = static_cast<std::uint8_t>(px & 0xFFu);
    pending_[pendingLen_++] = static_cast<std::uint8_t>(px >> 8);
  };
  std::size_t run = 1;
  while (pos_ + run < count_ && run < 129 && pixels_[pos_ + run] == pixels_[pos_]) {
    ++run;
  }
  if (run >= 2) {
    pending_[pendingLen_++] = static_cast<std::uint8_t>(0x80 + (run - 2));
    put(pixels_[pos_]);
    pos_ += run;
    return;
  }
  // Literals up to the next pair of equal pixels (where a run starts).
  std::size_t n = 1;
  while (pos_ + n < count_ && n < 128 && !(pos_ + n + 1 < count_ && pixels_[pos_ + n] == pixels_[pos_ + n + 1])) {
    ++n;
  }
  pending_[pendingLen_++] = static_cast<std::uint8_t>(n - 1);
  for (std::size_t i = 0; i < n; ++i) {
    put(pixels_[pos_ + i]);
  }
  pos_ += n;
}

std::size_t FrameEncoder::nextChunk(char* out, std::size_t cap) {
  while (pendingLen_ < kChunkBytes && pos_ < count_) {
    encodePacket();
  }
  const std::size_t take = pendingLen_ < kChunkBytes ? pendingLen_ : kChunkBytes;
  if (take == 0 || cap < (take + 2) / 3 * 4 + 1) {
    return 0;
  }
  const std::size_t len = base64(pending_, take, out);
  out[len] = '\0';
  std::memmove(pending_, pending_ + take, pendingLen_ - take);
  pendingLen_ -= take;
  encoded_ += take;
  return len;
}

// ---- the session ------------------------------------------------------------------

namespace {

const char* screenSourceName(ScreenSource s) {
  switch (s) {
    case ScreenSource::Game: return "game";
    case ScreenSource::Adapter: return "adapter";
    case ScreenSource::None: break;
  }
  return "none";
}

// Which picture the panel shows: the last frame pushed, or an adapter text
// screen drawn over it since.
const char* panelName(const FrameInfo& f) { return f.adapterOnPanel ? "adapter" : "engine"; }

unsigned long ul(std::uint32_t v) { return static_cast<unsigned long>(v); }

unsigned long long ull(std::uint64_t v) { return static_cast<unsigned long long>(v); }

constexpr std::uint32_t kMaxItems = 48;

}  // namespace

void Session::begin(const char* id) {
  outLen_ = 0;
  outOverflow_ = false;
  add("[tandem] test ");
  add(id);
  add(" ");
}

void Session::add(const char* text) {
  const std::size_t n = std::strlen(text);
  if (outLen_ + n + 1 > sizeof out_) {  // + 1: the '\n' finishLine adds
    outOverflow_ = true;
    return;
  }
  std::memcpy(out_ + outLen_, text, n);
  outLen_ += n;
}

void Session::addf(const char* format, ...) {
  char buf[kMaxOutLine];
  va_list args;
  va_start(args, format);
  const int n = std::vsnprintf(buf, sizeof buf, format, args);
  va_end(args);
  if (n < 0 || static_cast<std::size_t>(n) >= sizeof buf) {
    outOverflow_ = true;
    return;
  }
  add(buf);
}

void Session::addEscaped(std::string_view text, bool spaces, std::size_t maxChars) {
  if (outLen_ + 1 >= sizeof out_) {
    outOverflow_ = true;
    return;
  }
  // Cut (ending in "\~") at whichever is less: maxChars or the line's room.
  outLen_ += escapeInto(text, spaces, out_ + outLen_, std::min(maxChars, sizeof out_ - outLen_ - 1));
}

void Session::finishLine() {
  // Every field has a bounded width (tested at its maximum), so this only
  // guards the invariant that a line is written whole and ends in '\n'. If
  // it ever fires it is a device bug, reported in the grammar's own form.
  if (outOverflow_) {
    begin(cmd_.id);
    add("err - internal");
  }
  out_[outLen_++] = '\n';
}

void Session::ok(const char* format, ...) {
  char buf[kMaxOutLine];
  va_list args;
  va_start(args, format);
  const int n = std::vsnprintf(buf, sizeof buf, format, args);
  va_end(args);
  begin(cmd_.id);
  add("ok ");
  if (n < 0 || static_cast<std::size_t>(n) >= sizeof buf) {
    outOverflow_ = true;
  } else {
    add(buf);
  }
  finishLine();
  std::memcpy(terminal_, out_, outLen_);
  terminalLen_ = outLen_;
  outLen_ = 0;
  phase_ = Phase::Terminal;
}

void Session::err(const char* code, std::string_view detail) {
  begin(cmd_.id);
  add("err ");
  if (cmd_.verb.empty()) {
    add("-");
  } else {
    addEscaped(cmd_.verb, true, kErrVerbChars);
  }
  add(" ");
  add(code);
  if (!detail.empty()) {
    add(" detail=");
    addEscaped(detail, true, kErrDetailChars);
  }
  finishLine();
  std::memcpy(terminal_, out_, outLen_);
  terminalLen_ = outLen_;
  outLen_ = 0;
  phase_ = Phase::Terminal;
}

void Session::addRow(const char* kind, std::string_view text, bool spaces) {
  // "<kind> <escaped>\n" into rows_, if it fits; rows that don't are left
  // out and the terminal line says truncated=1.
  char buf[kMaxOutLine];
  const std::size_t kindLen = std::strlen(kind);
  if (kindLen + 2 >= sizeof buf) {
    return;
  }
  std::memcpy(buf, kind, kindLen);
  std::size_t n = kindLen;
  buf[n++] = ' ';
  // The device line adds "[tandem] test <id> " (at most 23 bytes) and '\n'.
  constexpr std::size_t kPrefixRoom = 24;
  n += escapeInto(text, spaces, buf + n, sizeof buf - n - kPrefixRoom);
  if (rowsLen_ + n + 1 > sizeof rows_) {
    rowsTruncated_ = true;
    return;
  }
  std::memcpy(rows_ + rowsLen_, buf, n);
  rowsLen_ += n;
  rows_[rowsLen_++] = '\n';
}

bool Session::nextItem(KeyPlan& plan, KeyEvent& event, bool& failed) {
  failed = false;
  const std::string_view args = cmd_.args;
  if (items_ == Items::Chars) {
    if (cursor_ >= args.size()) {
      return false;
    }
    const char c = args[cursor_++];
    if (!printable(c)) {
      failed = true;
      err("bad-char");
      return false;
    }
    event = characterKey(c);
  } else {
    const std::string_view t = token(args, cursor_);
    if (t.empty()) {
      return false;
    }
    if (items_ == Items::Hex) {
      std::uint8_t raw = 0;
      if (!parseHexByte(t, raw)) {
        failed = true;
        err("bad-hex", t);
        return false;
      }
      plan = KeyPlan{};
      plan.raw[plan.count++] = raw;
      return true;
    }
    if (!keyFromWord(t, event)) {
      failed = true;
      err("unknown-key", t);
      return false;
    }
  }
  if (feed_ == Feed::Raw && !planKey(event, target_.keyMap(), plan)) {
    failed = true;
    err("no-route");
    return false;
  }
  return true;
}

void Session::startInject(Feed feed, Items items) {
  feed_ = feed;
  items_ = items;
  // Check every item first, so a bad one rejects the command before any
  // key reaches the game.
  cursor_ = 0;
  itemCount_ = 0;
  KeyPlan plan;
  KeyEvent event{};
  bool failed = false;
  while (nextItem(plan, event, failed)) {
    ++itemCount_;
  }
  if (failed) {
    return;  // nextItem wrote the err
  }
  if (itemCount_ == 0 || itemCount_ > kMaxItems) {
    err(itemCount_ == 0 ? "bad-args" : "too-many");
    return;
  }
  cursor_ = 0;
  plan_ = KeyPlan{};
  planAt_ = 0;
  haveEvent_ = false;
  steps_ = 0;
  phase_ = Phase::Inject;
}

bool Session::refill() {
  bool failed = false;
  KeyPlan plan;
  KeyEvent event{};
  if (!nextItem(plan, event, failed) || failed) {
    return false;  // validated at the start, so only the end gets here
  }
  if (feed_ == Feed::Raw) {
    plan_ = plan;
    planAt_ = 0;
  } else {
    event_ = event;
    haveEvent_ = true;
  }
  return true;
}

bool Session::nextRaw(std::uint8_t& out) {
  if (phase_ != Phase::Inject || feed_ != Feed::Raw) {
    return false;
  }
  if (planAt_ >= plan_.count && !refill()) {
    return false;
  }
  out = plan_.raw[planAt_++];
  ++steps_;
  return true;
}

bool Session::nextEvent(KeyEvent& out) {
  if (phase_ != Phase::Inject || feed_ != Feed::Event) {
    return false;
  }
  if (!haveEvent_ && !refill()) {
    return false;
  }
  out = event_;
  haveEvent_ = false;
  ++steps_;
  return true;
}

void Session::startScreen() {
  char text[768];
  std::size_t len = 0;
  const ScreenSource source = target_.screen(text, sizeof text, len);
  const std::string_view all(text, len);
  rowsLen_ = 0;
  rowsAt_ = 0;
  rowsTruncated_ = false;
  std::uint32_t rows = 0;
  if (source != ScreenSource::None) {
    std::size_t from = 0;
    while (from <= all.size()) {
      std::size_t end = all.find('\n', from);
      if (end == std::string_view::npos) {
        end = all.size();
      }
      char kind[16];
      std::snprintf(kind, sizeof kind, "line %lu", ul(rows));
      addRow(kind, all.substr(from, end - from), false);
      ++rows;
      from = end + 1;
    }
  }
  const bool truncated = rowsTruncated_ || len >= sizeof text;
  ok("screen source=%s rows=%lu hash=%016llx%s", screenSourceName(source), ul(rows),
     ull(fnv1a64(all.data(), all.size())), truncated ? " truncated=1" : "");
  phase_ = rowsLen_ > 0 ? Phase::Rows : Phase::Terminal;
}

void Session::startState() {
  rowsLen_ = 0;
  rowsAt_ = 0;
  rowsTruncated_ = false;
  GameSnapshot snap;
  if (!target_.snapshot(snap)) {
    err("no-game", target_.mode());
    return;
  }
  addRow("adventure", snap.adventureDir, false);
  if (!snap.error.empty()) {
    addRow("error", snap.error, false);
  }
  for (const std::string& f : snap.flags) addRow("flag", f, false);
  for (const std::string& i : snap.items) addRow("item", i, false);
  const bool truncated = rowsTruncated_;
  // Widths chosen so the longest line fits kMaxOutLine with an 8-digit id
  // and ten-digit counts; longer values end in "\~".
  char screen[24], role[66], scene[66];
  screen[escapeInto(snap.screen.empty() ? "-" : snap.screen, true, screen, sizeof screen - 1)] = '\0';
  role[escapeInto(snap.roleId.empty() ? "-" : snap.roleId, true, role, sizeof role - 1)] = '\0';
  scene[escapeInto(snap.sceneId.empty() ? "-" : snap.sceneId, true, scene, sizeof scene - 1)] = '\0';
  ok("state screen=%s role=%s scene=%s flags=%lu items=%lu%s", screen, role, scene,
     ul(static_cast<std::uint32_t>(snap.flags.size())), ul(static_cast<std::uint32_t>(snap.items.size())),
     truncated ? " truncated=1" : "");
  phase_ = rowsLen_ > 0 ? Phase::Rows : Phase::Terminal;
}

void Session::startDump() {
  const FrameInfo f = target_.frame();
  if (f.pixels == nullptr || f.count == 0) {
    err("no-frame");
    return;
  }
  dumpHash_ = frameHash(f.pixels, f.count);
  dumpPresents_ = f.presents;
  dumpWidth_ = f.width;
  dumpHeight_ = f.height;
  encoder_.start(f.pixels, f.count);
  chunks_ = 0;
  phase_ = Phase::Dump;
}

void Session::start(std::uint32_t nowMs) {
  startMs_ = nowMs;
  const ParseError parsed = parseCommand(std::string_view(line_, lineLen_), cmd_);
  if (parsed != ParseError::None) {
    err(parsed == ParseError::NotTandem ? "not-tandem" : parsed == ParseError::BadId ? "bad-id" : "no-verb");
    return;
  }
  const std::string_view v = cmd_.verb;
  if (v == "hello") {
    char fw[49];
    fw[escapeInto(target_.firmware(), true, fw, sizeof fw - 1)] = '\0';
    ok("hello proto=%d fw=%s boot=%08lx reset=%s mode=%s up_ms=%lu", kProtocolVersion, fw, ul(target_.bootId()),
       target_.resetReason(), target_.mode(), ul(nowMs));
  } else if (v == "help") {
    ok("help verbs=hello,key,text,raw,ekey,etext,screen,frame,dump,sync,state,mem,cues,reset,help");
  } else if (v == "key") {
    startInject(Feed::Raw, Items::Words);
  } else if (v == "text") {
    startInject(Feed::Raw, Items::Chars);
  } else if (v == "raw") {
    startInject(Feed::Raw, Items::Hex);
  } else if (v == "ekey") {
    startInject(Feed::Event, Items::Words);
  } else if (v == "etext") {
    startInject(Feed::Event, Items::Chars);
  } else if (v == "screen") {
    startScreen();
  } else if (v == "state") {
    startState();
  } else if (v == "frame") {
    const FrameInfo f = target_.frame();
    if (f.pixels == nullptr) {
      err("no-frame");
    } else {
      ok("frame hash=%016llx w=%d h=%d pending=%d presents=%lu panel=%s disp_w=%d disp_h=%d",
         ull(frameHash(f.pixels, f.count)), f.width, f.height, f.pending ? 1 : 0, ul(f.presents),
         panelName(f), f.displayWidth, f.displayHeight);
    }
  } else if (v == "dump") {
    startDump();
  } else if (v == "sync") {
    // sync [<timeout_ms> [<quiet_ms>]]
    std::uint32_t ms = kSyncDefaultMs;
    std::uint32_t quiet = kSyncQuietDefaultMs;
    std::size_t at = 0;
    const std::string_view t1 = token(cmd_.args, at);
    const std::string_view t2 = token(cmd_.args, at);
    const std::string_view t3 = token(cmd_.args, at);
    if ((!t1.empty() && (!parseMs(t1, ms) || ms == 0 || ms > kSyncMaxMs)) ||
        (!t2.empty() && (!parseMs(t2, quiet) || quiet > kSyncMaxMs)) || !t3.empty()) {
      err("bad-args", cmd_.args);
      return;
    }
    timeoutMs_ = ms;
    quietMs_ = quiet;
    lastPresents_ = target_.frame().presents;
    quietSinceMs_ = nowMs;
    phase_ = Phase::Sync;
  } else if (v == "mem") {
    const Memory m = target_.memory();
    const DeviceReadings& r = m.readings;
    ok("mem up_ms=%lu heap_total=%lu heap_free=%lu heap_largest=%lu heap_min=%lu stack_size=%lu "
       "stack_free_min=%lu flash_refused=%lu formats_refused=%lu heap_start=%08lx",
       ul(m.uptimeMs), ul(r.heapTotal), ul(r.heapFree), ul(r.heapLargest), ul(r.heapMin), ul(m.stackSize),
       ul(r.stackFreeMin), ul(r.flashRefused), ul(r.formatsRefused), ul(m.heapStart));
  } else if (v == "cues") {
    Cue cues[16];
    const std::size_t n = target_.takeCues(cues, 16);
    char list[16 * 10 + 2] = "-";
    std::size_t at = 0;
    for (std::size_t i = 0; i < n; ++i) {
      const char* name = cueName(cues[i]);
      const std::size_t len = std::strlen(name);
      if (at + len + 2 > sizeof list) break;
      if (at > 0) list[at++] = ',';
      std::memcpy(list + at, name, len);
      at += len;
      list[at] = '\0';
    }
    ok("cues n=%lu list=%s", ul(static_cast<std::uint32_t>(n)), list);
  } else if (v == "reset") {
    ok("reset delay_ms=%lu", ul(kResetDelayMs));
    resetArmed_ = true;  // the timer starts once the reply is written
  } else {
    err("unknown-verb");
  }
}

void Session::advance(std::uint32_t nowMs) {
  if (phase_ == Phase::Inject) {
    const bool rest = feed_ == Feed::Raw ? planAt_ < plan_.count : haveEvent_;
    std::size_t probe = cursor_;
    const bool moreItems = items_ == Items::Chars ? cursor_ < cmd_.args.size() : !token(cmd_.args, probe).empty();
    if (!rest && !moreItems) {
      ok("%.*s items=%lu steps=%lu ms=%lu", static_cast<int>(cmd_.verb.size()), cmd_.verb.data(), ul(itemCount_),
         ul(steps_), ul(nowMs - startMs_));
    }
  } else if (phase_ == Phase::Sync) {
    // Still: the frame buffer holds the latest state (nothing pending) and
    // no frame was pushed for quietMs_, so an animation such as the
    // typewriter has finished.
    const FrameInfo f = target_.frame();
    const std::uint32_t waited = nowMs - startMs_;
    if (f.presents != lastPresents_ || f.pending) {
      lastPresents_ = f.presents;
      quietSinceMs_ = nowMs;
    }
    if (!f.pending && nowMs - quietSinceMs_ >= quietMs_) {
      ok("sync ms=%lu frame=%016llx presents=%lu panel=%s", ul(waited),
         ull(f.pixels ? frameHash(f.pixels, f.count) : 0), ul(f.presents), panelName(f));
    } else if (waited >= timeoutMs_) {
      char detail[24];
      std::snprintf(detail, sizeof detail, "%lums", ul(waited));
      err("timeout", detail);
    }
  }
}

bool Session::produceLine(std::uint32_t nowMs) {
  (void)nowMs;
  // A loop, not recursion: Rows and Dump each fall through to Terminal once,
  // and stack_bound.py then sees a plain bound.
  for (;;) {
    switch (phase_) {
      case Phase::Rows: {
        if (rowsAt_ >= rowsLen_) {
          phase_ = Phase::Terminal;
          continue;
        }
        const char* row = rows_ + rowsAt_;
        const char* end = static_cast<const char*>(std::memchr(row, '\n', rowsLen_ - rowsAt_));
        const std::size_t n = static_cast<std::size_t>(end - row);
        begin(cmd_.id);
        if (outLen_ + n + 1 > sizeof out_) {
          outOverflow_ = true;
        } else {
          std::memcpy(out_ + outLen_, row, n);
          outLen_ += n;
        }
        finishLine();
        rowsAt_ += n + 1;
        return true;
      }
      case Phase::Dump: {
        char chunk[kChunkBytes / 3 * 4 + 1];
        const std::size_t n = encoder_.nextChunk(chunk, sizeof chunk);
        if (n > 0) {
          begin(cmd_.id);
          addf("dump %lu ", ul(chunks_));
          add(chunk);
          finishLine();
          ++chunks_;
          return true;
        }
        // The frame must not have changed while it went out (a render between
        // passes would mix two frames). The present count catches a frame
        // that changed and changed back (its hash alone would not); the
        // hash, a change without a present.
        const FrameInfo f = target_.frame();
        if (f.pixels == nullptr || f.presents != dumpPresents_ || frameHash(f.pixels, f.count) != dumpHash_) {
          err("changed");
        } else {
          ok("dump fmt=rgb565le enc=rle16 w=%d h=%d bytes=%lu chunks=%lu hash=%016llx panel=%s", dumpWidth_,
             dumpHeight_, ul(static_cast<std::uint32_t>(encoder_.encodedBytes())), ul(chunks_), ull(dumpHash_),
             panelName(f));
        }
        continue;  // err/ok left the terminal line, phase Terminal
      }
      case Phase::Terminal:
        std::memcpy(out_, terminal_, terminalLen_);
        outLen_ = terminalLen_;
        phase_ = resetArmed_ ? Phase::ResetWait : Phase::Idle;
        return true;
      case Phase::Idle:
      case Phase::Inject:
      case Phase::Sync:
      case Phase::ResetWait:
        return false;
    }
    return false;
  }
}

void Session::afterPass(std::uint32_t nowMs) {
  advance(nowMs);
  for (;;) {
    if (outLen_ == 0 && !produceLine(nowMs)) {
      if (phase_ != Phase::Idle) {
        break;
      }
      // Framing problems first, then the next command.
      overlong_ += framer_.takeOverlong();
      busy_ += framer_.takeBusy();
      stale_ += framer_.takeStale();
      std::uint32_t* const counter = overlong_ > 0 ? &overlong_ : busy_ > 0 ? &busy_ : stale_ > 0 ? &stale_ : nullptr;
      if (counter != nullptr) {
        const char* code = counter == &overlong_ ? "line-too-long" : counter == &busy_ ? "busy" : "stale";
        char count[12];
        std::snprintf(count, sizeof count, "%lu", ul(*counter));
        *counter = 0;
        cmd_ = Command{};
        err(code, count);
        continue;
      }
      if (!framer_.popLine(line_, lineLen_)) {
        break;
      }
      start(nowMs);
      advance(nowMs);
      continue;
    }
    if (sink_.room() < outLen_ + kStatusHeadroom) {
      break;
    }
    sink_.write(out_, outLen_);
    outLen_ = 0;
    if (phase_ == Phase::ResetWait && resetAtMs_ == 0) {
      resetAtMs_ = nowMs == 0 ? 1 : nowMs;
    }
  }
}

bool Session::restartDue(std::uint32_t nowMs) const {
  return phase_ == Phase::ResetWait && resetAtMs_ != 0 && nowMs - resetAtMs_ >= kResetDelayMs;
}

}  // namespace tandem::cardputer::testhooks

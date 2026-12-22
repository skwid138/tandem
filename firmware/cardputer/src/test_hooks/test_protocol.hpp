#pragma once

// The test build's serial protocol: framing, parsing, key planning, frame
// encoding and command dispatch. Pure C++, so the host tests drive all of it;
// the device glue (test_main.cpp) supplies a Target and the serial port.
// Specification, boundaries and measurements: docs/research/test-build.md.
//
// Only env:cardputer-test compiles this (TANDEM_FW_TEST_HOOKS). The release
// environments exclude the whole test_hooks/ folder (platformio.ini), and
// post_build.py rejects a release image that contains any of it.

#if !defined(TANDEM_FW_TEST_HOOKS)
#error "test_hooks/ belongs to env:cardputer-test only (TANDEM_FW_TEST_HOOKS); never to a release build"
#endif

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "key_translator.hpp"
#include "status_report.hpp"
#include "tandem/cue.hpp"
#include "tandem/game.hpp"
#include "tandem/input.hpp"

namespace tandem::cardputer::testhooks {

// 2: frame reports the buffer's size and disp_w/disp_h, dump and sync add
// panel=, mem adds heap_start, a stale partial line is dropped (err - stale),
// error fields end in "\~" when cut, and protocol lines leave room for
// status lines.
inline constexpr int kProtocolVersion = 2;
// A host line, without its line end. Longer lines are rejected whole.
inline constexpr std::size_t kMaxLine = 160;
// The longest line the device writes, '\n' included.
inline constexpr std::size_t kMaxOutLine = 256;

// ---- hashes ----------------------------------------------------------------

inline constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ull;

// FNV-1a, 64 bits, continuing from `hash`.
std::uint64_t fnv1a64(const void* data, std::size_t size, std::uint64_t hash = kFnvOffset);

// The frame hash: FNV-1a 64 over every pixel's two bytes, low byte first,
// row-major. Independent of the host's byte order, so the simulator or the
// headless runner can compute it from their own Framebuffer.
std::uint64_t frameHash(const std::uint16_t* pixels, std::size_t count);

// ---- text in device lines ----------------------------------------------------

// Copies `in` to `out` with the protocol's escapes: '\\' -> "\\\\", '[' ->
// "\\x5b" (so no payload can contain "[tandem] status " for the summary
// tools to misread), bytes outside 0x20..0x7E -> "\\xHH", and with `spaces`
// also ' ' -> "\\x20" and '=' -> "\\x3d" (for key=value fields). If it does
// not fit in `cap` bytes, it is cut at an escape boundary and ends in "\\~".
// Returns the length written (no terminator).
std::size_t escapeInto(std::string_view in, bool spaces, char* out, std::size_t cap);

// ---- framing -------------------------------------------------------------------

// Splits the host's bytes into test command lines and everything else. A
// line that starts with '@' (at the start of the stream or after CR or LF)
// is a command line, ended by CR or LF (CR LF counts as one end). Every
// other byte, line ends included, is an "ask": in the release build any
// byte asks for a status report, and the test build keeps that for
// everything that isn't a command, so a newline from a monitor or Session
// 28's capture tool still asks.
//
// A command line left unfinished (a host that stopped mid-line) is dropped
// when an '@' arrives kStaleMs or more after the line's last byte: that '@'
// starts a new command line. Not a plain timeout, so someone typing a
// command by hand in a terminal can pause.
class LineFramer {
 public:
  static constexpr int kQueue = 2;  // complete lines waiting for the session
  static constexpr std::uint32_t kStaleMs = 500;

  void feed(std::uint8_t byte, std::uint32_t nowMs);

  std::uint32_t asks() const { return asks_; }
  bool takeAsk();

  // The oldest complete line, copied to `out` (kMaxLine bytes); false if none.
  bool popLine(char* out, std::size_t& len);

  // Framing problems since the last call: lines longer than kMaxLine, lines
  // dropped because kQueue lines were already waiting, and unfinished lines
  // dropped as stale.
  std::uint32_t takeOverlong();
  std::uint32_t takeBusy();
  std::uint32_t takeStale();

 private:
  enum class State : std::uint8_t { LineStart, Other, Command, AfterCr };
  void endCommand();

  State state_ = State::LineStart;
  char current_[kMaxLine] = {};
  std::size_t len_ = 0;
  bool overflow_ = false;
  char lines_[kQueue][kMaxLine] = {};
  std::size_t lens_[kQueue] = {};
  int head_ = 0;
  int count_ = 0;
  std::uint32_t asks_ = 0;
  std::uint32_t overlong_ = 0;
  std::uint32_t busy_ = 0;
  std::uint32_t stale_ = 0;
  std::uint32_t lastByteMs_ = 0;
  bool haveByte_ = false;
};

// ---- commands ------------------------------------------------------------------

// "@tandem [<id>] <verb> [<args>]". The views point into the parsed line.
struct Command {
  char id[9] = {'-', '\0'};  // 1-8 decimal digits, or "-" when the host gave none
  std::string_view verb;
  std::string_view args;  // everything after the verb and one space
};

enum class ParseError : std::uint8_t { None, NotTandem, BadId, NoVerb };

ParseError parseCommand(std::string_view line, Command& out);

// The key-script names (platform/host/key_script.hpp): enter esc escape up
// down left right tab bksp backspace space.
bool keyFromWord(std::string_view word, KeyEvent& out);

// ---- keys at the keyboard controller -----------------------------------------------

// The printed grid: 4 rows of 14 keys (keyboard.cpp, codesAt).
inline constexpr int kGridColumns = 14;
inline constexpr int kGridRows = 4;

// The base, Shift and Fn codes of the key at column `x`, row `y`: the
// device's M5Cardputer table, or a copy of it in the host tests.
using CodesAt = KeyCodes (*)(int x, int y);

// The TCA8418 KEY_EVENT byte for the key at (x, y): the inverse of
// decodeKeyEvent (tca8418.hpp).
std::uint8_t rawEvent(int x, int y, bool pressed);

// The raw events that type `event` on the real keyboard: at most a modifier
// press, the key's press and release, and the modifier's release.
struct KeyPlan {
  int count = 0;
  std::uint8_t raw[4] = {};
};

// Finds the plan by asking the real KeyTranslator which key, alone, with
// Shift or with Fn, produces `event`, so the plan follows the translator's
// rules (the Fn layer, keys that never type). False if no key does.
bool planKey(const KeyEvent& event, CodesAt codesAt, KeyPlan& out);

// ---- frame dump ------------------------------------------------------------------

// Encoded bytes per dump line: 192 base64 characters.
inline constexpr std::size_t kChunkBytes = 144;

// Streams a frame as "rle16" packets, base64 encoded, one chunk at a time,
// with no allocation. A packet starts with a byte h: h < 0x80 is h + 1
// literal pixels; h >= 0x80 is one pixel repeated h - 0x7E times (2..129).
// Each pixel is two bytes, low byte first.
class FrameEncoder {
 public:
  void start(const std::uint16_t* pixels, std::size_t count);
  bool done() const { return pos_ >= count_ && pendingLen_ == 0; }
  // Base64 of the next chunk into `out` (at least 193 bytes), NUL-ended;
  // returns its length, 0 when done.
  std::size_t nextChunk(char* out, std::size_t cap);
  std::size_t encodedBytes() const { return encoded_; }

 private:
  void encodePacket();

  const std::uint16_t* pixels_ = nullptr;
  std::size_t count_ = 0;
  std::size_t pos_ = 0;
  std::size_t encoded_ = 0;
  std::uint8_t pending_[kChunkBytes + 1 + 2 * 128] = {};
  std::size_t pendingLen_ = 0;
};

// ---- the device, as the session sees it ---------------------------------------

enum class ScreenSource : std::uint8_t { None, Game, Adapter };

struct FrameInfo {
  const std::uint16_t* pixels = nullptr;  // the frame buffer as last rendered
  std::size_t count = 0;                  // width * height
  int width = 0;                          // the frame buffer's size
  int height = 0;
  int displayWidth = 0;  // the panel's size as M5GFX reports it (status lines' disp_w, disp_h)
  int displayHeight = 0;
  bool pending = false;         // the game changed since that render
  std::uint32_t presents = 0;   // frames pushed to the panel since boot
  bool adapterOnPanel = false;  // an adapter text screen was drawn after the last push
};

struct Memory {
  DeviceReadings readings;
  std::uint32_t uptimeMs = 0;
  std::uint32_t stackSize = 0;
  // Where the heap starts (_heap_start): the test build's own static data
  // moves it, so its heap figures are lower than a release build's by the
  // difference (docs/research/test-build.md, Measurements).
  std::uint32_t heapStart = 0;
};

class Target {
 public:
  virtual ~Target() = default;
  virtual const char* firmware() = 0;
  virtual std::uint32_t bootId() = 0;
  virtual const char* resetReason() = 0;
  virtual const char* mode() = 0;  // "error", "waiting" or "playing"
  virtual CodesAt keyMap() = 0;
  // The screen as text, rows joined by '\n', into `out` (cut at `cap`).
  virtual ScreenSource screen(char* out, std::size_t cap, std::size_t& len) = 0;
  // False when no game exists (the adapter's own screens).
  virtual bool snapshot(GameSnapshot& out) = 0;
  virtual FrameInfo frame() = 0;
  virtual Memory memory() = 0;
  virtual std::size_t takeCues(Cue* out, std::size_t capacity) = 0;
};

// ---- the session ------------------------------------------------------------------

// One command at a time, in the order received. Key commands feed their
// events one per loop pass; every command ends with exactly one "ok" or
// "err" line, after its data lines. Lines are written whole, only when the
// port has room for all of a line, as the status lines are; a line that
// doesn't fit waits for a later pass and is never dropped or split.
class Session {
 public:
  static constexpr std::uint32_t kResetDelayMs = 300;
  static constexpr std::uint32_t kSyncDefaultMs = 3000;
  static constexpr std::uint32_t kSyncMaxMs = 60000;
  // How long no new frame may be pushed before sync calls the screen still:
  // longer than the firmware's 33 ms frame interval and the typewriter's
  // step between characters.
  static constexpr std::uint32_t kSyncQuietDefaultMs = 250;
  static constexpr std::size_t kCaptureBytes = 2048;
  // Free space left in the port's buffer after a protocol line, so a dump
  // never crowds out the status lines (each at most
  // StatusReporter::kLineCapacity).
  static constexpr std::size_t kStatusHeadroom = 512;
  // The most an error line's verb and detail take once escaped; longer ones
  // are cut and end in "\~".
  static constexpr std::size_t kErrVerbChars = 16;
  static constexpr std::size_t kErrDetailChars = 64;

  Session(Target& target, LineSink& sink) : target_(target), sink_(sink) {}

  // The serial port's input, byte by byte, with the time it was read.
  void feed(std::uint8_t byte, std::uint32_t nowMs) { framer_.feed(byte, nowMs); }
  // Input that wasn't a command: the release build's "any byte asks".
  std::uint32_t asks() const { return framer_.asks(); }
  bool takeAsk() { return framer_.takeAsk(); }

  // The next engine KeyEvent to deliver (ekey, etext): one per loop pass.
  bool nextEvent(KeyEvent& out);
  // The next keyboard-controller event (key, text, raw): one per poll.
  bool nextRaw(std::uint8_t& out);

  // After every loop pass: finishes, advances and starts commands, and
  // writes what the port can take.
  void afterPass(std::uint32_t nowMs);

  // True once a reset's reply has been written for kResetDelayMs.
  bool restartDue(std::uint32_t nowMs) const;

  bool idle() const { return phase_ == Phase::Idle && outLen_ == 0; }

 private:
  enum class Phase : std::uint8_t { Idle, Inject, Sync, Dump, Rows, Terminal, ResetWait };
  enum class Feed : std::uint8_t { None, Raw, Event };
  enum class Items : std::uint8_t { Words, Chars, Hex };

  void start(std::uint32_t nowMs);
  void startInject(Feed feed, Items items);
  void startScreen();
  void startState();
  void startDump();
  bool refill();
  bool nextItem(KeyPlan& plan, KeyEvent& event, bool& failed);
  bool produceLine(std::uint32_t nowMs);
  void advance(std::uint32_t nowMs);

  // Line building into out_.
  void begin(const char* id);
  void add(const char* text);
  void addf(const char* format, ...) __attribute__((format(printf, 2, 3)));
  void addEscaped(std::string_view text, bool spaces, std::size_t maxChars = kMaxOutLine);
  void finishLine();
  void ok(const char* format, ...) __attribute__((format(printf, 2, 3)));
  void err(const char* code, std::string_view detail = {});
  void addRow(const char* kind, std::string_view text, bool spaces);

  Target& target_;
  LineSink& sink_;
  LineFramer framer_;

  Phase phase_ = Phase::Idle;
  char line_[kMaxLine] = {};
  std::size_t lineLen_ = 0;
  Command cmd_;
  std::uint32_t startMs_ = 0;

  // Key injection: the command's items, consumed one at a time.
  Feed feed_ = Feed::None;
  Items items_ = Items::Words;
  std::size_t cursor_ = 0;
  KeyPlan plan_;
  int planAt_ = 0;
  KeyEvent event_{};
  bool haveEvent_ = false;
  std::uint32_t steps_ = 0;
  std::uint32_t itemCount_ = 0;

  // Sync.
  std::uint32_t timeoutMs_ = 0;
  std::uint32_t quietMs_ = 0;
  std::uint32_t lastPresents_ = 0;
  std::uint32_t quietSinceMs_ = 0;

  // Data lines prepared at the start of a command ("<kind> <escaped>\n" each).
  char rows_[kCaptureBytes] = {};
  std::size_t rowsLen_ = 0;
  std::size_t rowsAt_ = 0;
  bool rowsTruncated_ = false;
  char terminal_[kMaxOutLine] = {};
  std::size_t terminalLen_ = 0;

  // Dump.
  FrameEncoder encoder_;
  std::uint64_t dumpHash_ = 0;
  std::uint32_t dumpPresents_ = 0;
  int dumpWidth_ = 0;
  int dumpHeight_ = 0;
  std::uint32_t chunks_ = 0;

  // Framing problems not yet reported.
  std::uint32_t overlong_ = 0;
  std::uint32_t busy_ = 0;
  std::uint32_t stale_ = 0;

  // Reset.
  bool resetArmed_ = false;
  std::uint32_t resetAtMs_ = 0;

  // The line being written.
  char out_[kMaxOutLine] = {};
  std::size_t outLen_ = 0;
  bool outOverflow_ = false;
};

}  // namespace tandem::cardputer::testhooks

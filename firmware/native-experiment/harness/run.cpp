// tandem-fw-native: runs the Cardputer firmware's own setup() and loop()
// (firmware/cardputer/src, compiled for the host) on the virtual board, drives
// it with a key script through the virtual keyboard controller, and reports
// what a person or a test rig could observe on a device: the panel's pixels,
// the serial lines and the card's files. One process is one device boot.
//
// Usage: see usage() below and ../README.md. Output: one JSON object on
// stdout ("version": 1); logs on stderr. Exit codes: 0 every check passed,
// 1 a check failed, 2 usage, 4 the firmware hung (virtual time limit),
// 77 a scripted power cut, 78 the firmware called esp_restart().

#include <M5Cardputer.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "key_script.hpp"
#include "png_writer.hpp"
#include "tandem/framebuffer.hpp"
#include "version.hpp"
#include "virtual_board.hpp"

// The engine's own footer geometry and warning colour (engine/src, private to
// the engine; a research harness may look): a "Saving failed!" footer is
// asserted from the pixels, not from a screenshot someone has to look at.
#include "draw.hpp"
#include "layout.hpp"

// The ADV's panel as the DEVICE path configures it: M5GFX's generated board
// data. The SDL path has its own generic 240 x 135 entry shared by five
// boards (M5GFX.cpp, init_impl), so the geometry check below compares the two
// rather than trusting that entry. The two names are ESP-IDF's SPI host enum,
// defined only so the header parses on the host.
#define SPI2_HOST 1
#define SPI3_HOST 2
#include "board_detect/m5/generated/esp32s3_board_data.hpp"
#undef SPI2_HOST
#undef SPI3_HOST

// The firmware's entry points (firmware/cardputer/src/main.cpp).
void setup();
void loop();

namespace {

using native::board;

struct Options {
  native::BoardConfig board;
  std::string script;
  std::string snapDir;
  std::uint32_t holdMs = 50;
  std::uint32_t gapMs = 100;
  std::uint32_t settleMs = 3000;
  // The firmware rotation that is upright landscape on the device. #28 chose
  // 0; 0 against 2 (the same landscape turned 180 degrees) is for the device
  // to confirm, so it is a parameter, not a fact of the harness.
  int expectRotation = 0;
  // Virtual time stops when the firmware stops calling delay(): a loop that
  // spins without it would hang the run, so wall-clock time is bounded too.
  std::uint32_t wallTimeoutMs = 60000;
  bool sdlLoop = false;
  bool realtime = false;
};

// Logical size at firmware rotation r on the device panel:
// Panel_LCD::setRotation uses (r + offset_rotation) & 3, and an odd internal
// rotation swaps the panel's width and height.
namespace adv = m5gfx::board_detect::m5::specs::cardputer_adv::panel_st7789v2;
constexpr int deviceWidth(int r) { return ((r + adv::rotation_offset) & 1) ? adv::height : adv::width; }
constexpr int deviceHeight(int r) { return ((r + adv::rotation_offset) & 1) ? adv::width : adv::height; }
static_assert(deviceWidth(0) == tandem::kScreenWidth && deviceHeight(0) == tandem::kScreenHeight,
              "on the device panel, rotation 0 is the engine's 240 x 135");

struct Snap {
  std::string name;
  int logicalWidth = 0;
  int logicalHeight = 0;
  int physicalWidth = 0;
  int physicalHeight = 0;
  bool physicalEqualsLogical = false;
  bool footerWarning = false;  // warning-coloured pixels in the engine's footer rows
  std::uint32_t fnv = 0;
  std::string png;
};

constexpr std::uint32_t kIdleWindowMs = 12000;

Options opt;
std::uint64_t passes = 0;
std::vector<Snap> snaps;
std::vector<std::string> failures;
std::chrono::steady_clock::time_point wallStart;

void usage(std::FILE* out) {
  std::fprintf(out,
               "usage: tandem-fw-native --sd <dir> [--keys <script> | --keys-file <path>]\n"
               "         [--serial-log <path>] [--content-log <path>] [--snap-dir <dir>] [--reset-reason <name>]\n"
               "         [--boot-id <hex>] [--start-ms <n>] [--no-card] [--host-absent | --host-stalled]\n"
               "         [--expect-rotation 0|2] [--wall-timeout-ms <n>]\n"
               "         [--hold-ms <n>] [--gap-ms <n>] [--settle-ms <n>] [--max-virtual-ms <n>]\n"
               "         [--tca-cfg <hex>] [--tca-overflow-needs-cfg] [--sdl-loop] [--realtime] [--echo]\n"
               "  Runs firmware/cardputer/src natively on a virtual Cardputer ADV whose SD card is <dir>\n"
               "  (the firmware reads <dir>/tandem/adventures and writes <dir>/tandem/saves).\n"
               "  Key scripts use tandem-headless syntax; lines starting with '@' are board actions:\n"
               "  @ask  @card out|in  @snap <name>  @burst <n>  @burst-after-shift <n>\n"
               "  @burst-holding-shift <n>  @int-stuck <ms>  @i2c-fail <n>  @hold <key> <ms>\n"
               "  @hold-press <key> <ms> <other key> <ms into the hold>\n"
               "  @host reading|stalled|absent  @power-cut-on-save <n>  @sd-read-errors <n>\n");
}

int resetReasonFor(const std::string& name) {
  static const char* const kNames[] = {"unknown", "poweron", "ext",       "sw",   "panic", "int_wdt",
                                       "task_wdt", "wdt",    "deepsleep", "brownout", "sdio", "usb",
                                       "jtag",     "efuse",  "pwr_glitch", "cpu_lockup"};
  for (int i = 0; i < static_cast<int>(sizeof kNames / sizeof kNames[0]); ++i) {
    if (name == kNames[i]) return i;
  }
  return -1;
}

// --- driving the firmware ----------------------------------------------------

void pass() {
  board.heap.accounting = true;
  loop();  // ends in delay(5), which advances the virtual clock
  board.heap.accounting = false;
  ++passes;
  if (opt.sdlLoop) lgfx::Panel_sdl::loop();
  if (opt.realtime) {
    const auto due = wallStart + std::chrono::microseconds(board.nowUs - opt.board.startMs * 1000);
    std::this_thread::sleep_until(due);
  }
}

void runFor(std::uint32_t ms) {
  const std::uint64_t until = board.nowUs + static_cast<std::uint64_t>(ms) * 1000;
  while (board.nowUs < until) pass();
}

// A key on the printed 4 x 14 grid, and the modifier held with it (Shift or
// Fn), found in M5Cardputer's own table: the inverse of what the firmware's
// translator does with that table.
struct Chord {
  int x = -1;
  int y = -1;
  int modX = -1;
  int modY = -1;
};

bool isNonCharacterKey(std::uint8_t base) {
  return base == KEY_TAB || base == KEY_BACKSPACE || base == KEY_ENTER || base == KEY_FN ||
         base == KEY_LEFT_SHIFT || base == KEY_LEFT_CTRL || base == KEY_LEFT_ALT || base == KEY_OPT;
}

bool findKey(int layer, std::uint8_t code, bool characterKeysOnly, int& x, int& y) {
  for (int row = 0; row < 4; ++row) {
    for (int col = 0; col < 14; ++col) {
      const KeyValue_t& v = _key_value_map[row][col];
      const auto base = static_cast<std::uint8_t>(v.value_first);
      if (characterKeysOnly && isNonCharacterKey(base)) continue;
      const auto value = static_cast<std::uint8_t>(layer == 0 ? v.value_first
                                                   : layer == 1 ? v.value_second
                                                                : v.value_third);
      if (value == code) {
        x = col;
        y = row;
        return true;
      }
    }
  }
  return false;
}

bool chordFor(const tandem::KeyEvent& e, Chord& c) {
  using tandem::Key;
  int fnX = 0, fnY = 0, shiftX = 0, shiftY = 0;
  findKey(0, KEY_FN, false, fnX, fnY);
  findKey(0, KEY_LEFT_SHIFT, false, shiftX, shiftY);
  switch (e.key) {
    case Key::Character: {
      const auto ch = static_cast<std::uint8_t>(e.ch);
      if (findKey(0, ch, true, c.x, c.y)) return true;
      if (findKey(1, ch, true, c.x, c.y)) {
        c.modX = shiftX;
        c.modY = shiftY;
        return true;
      }
      return false;
    }
    case Key::Enter: return findKey(0, KEY_ENTER, false, c.x, c.y);
    case Key::Backspace: return findKey(0, KEY_BACKSPACE, false, c.x, c.y);
    case Key::Tab: return findKey(0, KEY_TAB, false, c.x, c.y);
    default: break;
  }
  const std::uint8_t fnCode = e.key == Key::Escape ? KEY_ESCAPE
                              : e.key == Key::Up   ? KEY_UP
                              : e.key == Key::Down ? KEY_DOWN
                              : e.key == Key::Left ? KEY_LEFT
                                                   : KEY_RIGHT;
  if (!findKey(2, fnCode, false, c.x, c.y)) return false;
  c.modX = fnX;
  c.modY = fnY;
  return true;
}

// Printed (x, y) to the TCA8418's matrix: the inverse of tca8418.cpp's
// decodeKeyEvent (x = 2 * row + (column > 3), y = column % 4).
void keyAt(int x, int y, bool pressed) {
  const int row = x / 2;
  const int column = y + 4 * (x % 2);
  board.tca.keyEvent(row, column, pressed);
}

void pressChord(const Chord& c, std::uint32_t holdMs) {
  const bool mod = c.modX >= 0;
  if (mod) {
    keyAt(c.modX, c.modY, true);
    runFor(20);
  }
  keyAt(c.x, c.y, true);
  runFor(holdMs);
  keyAt(c.x, c.y, false);
  if (mod) {
    runFor(20);
    keyAt(c.modX, c.modY, false);
  }
  runFor(opt.gapMs);
}

// --- observing the panel -----------------------------------------------------

std::uint32_t fnv1a(const std::vector<lgfx::rgb565_t>& px) {
  std::uint32_t h = 2166136261u;
  for (const auto& p : px) {
    h = (h ^ (p.raw & 0xFF)) * 16777619u;
    h = (h ^ (p.raw >> 8)) * 16777619u;
  }
  return h;
}

// Reads the panel twice: as the firmware addresses it (its rotation), and at
// the rotation taken as upright (--expect-rotation): what a camera on the
// device would show if that rotation is the right way up.
Snap snapshot(const std::string& name) {
  auto& d = M5.Display;
  Snap s;
  s.name = name;
  const int r = d.getRotation();
  s.logicalWidth = d.width();
  s.logicalHeight = d.height();
  std::vector<lgfx::rgb565_t> logical(static_cast<std::size_t>(s.logicalWidth * s.logicalHeight));
  d.readRect(0, 0, s.logicalWidth, s.logicalHeight, logical.data());
  if (s.logicalWidth == tandem::kScreenWidth && s.logicalHeight == tandem::kScreenHeight) {
    for (int y = tandem::detail::kFooterTop; y < s.logicalHeight && !s.footerWarning; ++y) {
      for (int x = 0; x < s.logicalWidth; ++x) {
        if (logical[static_cast<std::size_t>(y * s.logicalWidth + x)].raw == tandem::detail::palette::kWarning) {
          s.footerWarning = true;
          break;
        }
      }
    }
  }
  d.setRotation(static_cast<std::uint_fast8_t>(opt.expectRotation));
  s.physicalWidth = d.width();
  s.physicalHeight = d.height();
  std::vector<lgfx::rgb565_t> physical(static_cast<std::size_t>(s.physicalWidth * s.physicalHeight));
  d.readRect(0, 0, s.physicalWidth, s.physicalHeight, physical.data());
  d.setRotation(r);
  s.fnv = fnv1a(physical);
  s.physicalEqualsLogical = s.logicalWidth == s.physicalWidth && s.logicalHeight == s.physicalHeight &&
                            std::memcmp(logical.data(), physical.data(), logical.size() * sizeof(logical[0])) == 0;
  if (!opt.snapDir.empty() && s.physicalWidth == tandem::kScreenWidth && s.physicalHeight == tandem::kScreenHeight) {
    tandem::Framebuffer frame;
    for (int y = 0; y < s.physicalHeight; ++y) {
      for (int x = 0; x < s.physicalWidth; ++x) {
        frame.setPixel(x, y, physical[static_cast<std::size_t>(y * s.physicalWidth + x)].raw);
      }
    }
    s.png = opt.snapDir + "/" + name + ".png";
    if (!tandem::host::writePng(frame, s.png)) {
      failures.push_back("could not write " + s.png);
    }
  }
  return s;
}

// --- the script --------------------------------------------------------------

bool runStep(const tandem::host::ScriptStep& step) {
  if (step.kind == tandem::host::ScriptStep::Kind::Wait) {
    runFor(step.waitMs);
    return true;
  }
  Chord c;
  if (!chordFor(step.key, c)) {
    std::fprintf(stderr, "native: no key on the Cardputer gives %s\n", tandem::host::describeStep(step).c_str());
    return false;
  }
  pressChord(c, opt.holdMs);
  return true;
}

bool parseOne(const std::string& word, tandem::host::ScriptStep& step) {
  const auto parsed = tandem::host::parseKeyScript(word);
  if (!parsed.ok || parsed.steps.size() != 1) return false;
  step = parsed.steps.front();
  return true;
}

// Returns false on a usage error in the script.
bool runDirective(const std::string& line, int lineNo) {
  std::istringstream in(line.substr(1));
  std::string verb;
  in >> verb;
  auto bad = [&](const char* why) {
    std::fprintf(stderr, "native: script line %d: %s: %s\n", lineNo, why, line.c_str());
    return false;
  };
  if (verb == "ask") {
    native::serialInject('?');
    runFor(opt.gapMs);
  } else if (verb == "card") {
    std::string state;
    in >> state;
    if (state != "out" && state != "in") return bad("expected out or in");
    native::setCardPresent(state == "in");
    runFor(opt.gapMs);
  } else if (verb == "snap") {
    std::string name;
    in >> name;
    if (name.empty()) return bad("expected a name");
    snaps.push_back(snapshot(name));
  } else if (verb == "burst" || verb == "burst-holding-shift" || verb == "burst-after-shift") {
    int n = 0;
    in >> n;
    if (n <= 0) return bad("expected a count");
    // Queued between two polls: n Ctrl presses and releases (modifiers make
    // no KeyEvent, so only the overflow handling shows). The controller keeps
    // the oldest 10 events and loses the rest.
    //   burst-after-shift: Shift is pressed and polled first, and its release
    //   comes after the burst, so it is lost: the firmware must forget keys
    //   held before the overflowing batch.
    //   burst-holding-shift: Shift's press is in the same batch, so it is
    //   kept while its release (and the last Ctrl release) is lost: the
    //   firmware must also forget keys pressed within the batch.
    int cx = 0, cy = 0, sx = 0, sy = 0;
    findKey(0, KEY_LEFT_CTRL, false, cx, cy);
    findKey(0, KEY_LEFT_SHIFT, false, sx, sy);
    const bool shift = verb != "burst";
    if (shift) keyAt(sx, sy, true);
    if (verb == "burst-after-shift") runFor(opt.gapMs);
    for (int i = 0; i < n; ++i) {
      keyAt(cx, cy, true);
      keyAt(cx, cy, false);
    }
    if (shift) keyAt(sx, sy, false);
    runFor(opt.gapMs);
  } else if (verb == "int-stuck") {
    int ms = 0;
    in >> ms;
    if (ms <= 0) return bad("expected milliseconds");
    board.tca.intStuck = true;
    runFor(static_cast<std::uint32_t>(ms));
    board.tca.intStuck = false;
    runFor(opt.gapMs);
  } else if (verb == "i2c-fail") {
    int n = 0;
    in >> n;
    if (n <= 0) return bad("expected a count");
    board.i2cFailuresLeft = n;
  } else if (verb == "host") {
    std::string state;
    in >> state;
    if (state != "reading" && state != "stalled" && state != "absent") return bad("expected reading, stalled or absent");
    native::setHost(state == "reading" ? native::Host::Reading
                    : state == "stalled" ? native::Host::Stalled
                                         : native::Host::Absent);
  } else if (verb == "sd-read-errors") {
    int n = 0;
    in >> n;
    if (n <= 0) return bad("expected a count");
    board.sd.saveReadErrorsLeft = static_cast<std::uint32_t>(n);
  } else if (verb == "hold") {
    std::string word;
    int ms = 0;
    in >> word >> ms;
    tandem::host::ScriptStep step;
    Chord c;
    if (!parseOne(word, step) || step.kind != tandem::host::ScriptStep::Kind::Key || ms <= 0 ||
        !chordFor(step.key, c)) {
      return bad("expected a key and milliseconds");
    }
    pressChord(c, static_cast<std::uint32_t>(ms));
  } else if (verb == "hold-press") {
    // Another key pressed (for --hold-ms) while one is held: a held key's repeat must
    // end there. Neither may need a modifier, and the other key's press and release
    // both fall within the hold.
    std::string word, otherWord;
    int ms = 0, at = 0;
    in >> word >> ms >> otherWord >> at;
    tandem::host::ScriptStep step, otherStep;
    Chord c, o;
    if (!parseOne(word, step) || step.kind != tandem::host::ScriptStep::Kind::Key || !chordFor(step.key, c) ||
        !parseOne(otherWord, otherStep) || otherStep.kind != tandem::host::ScriptStep::Kind::Key ||
        !chordFor(otherStep.key, o) || c.modX >= 0 || o.modX >= 0 || at <= 0 ||
        static_cast<long>(at) + static_cast<long>(opt.holdMs) >= ms) {
      return bad("expected a key, milliseconds, another key and when to press it within the hold");
    }
    keyAt(c.x, c.y, true);
    runFor(static_cast<std::uint32_t>(at));
    keyAt(o.x, o.y, true);
    runFor(opt.holdMs);
    keyAt(o.x, o.y, false);
    runFor(static_cast<std::uint32_t>(ms - at) - opt.holdMs);
    keyAt(c.x, c.y, false);
    runFor(opt.gapMs);
  } else if (verb == "power-cut-on-save") {
    int n = -1;
    in >> n;
    if (n < 0) return bad("expected a count from 0");
    board.sd.powerCutOnSaveOpen = static_cast<int>(board.sd.saveOpens) + n;
  } else {
    return bad("unknown board action");
  }
  return true;
}

bool runScript(const std::string& script) {
  std::istringstream in(script);
  std::string line;
  int lineNo = 0;
  while (std::getline(in, line)) {
    ++lineNo;
    const std::size_t start = line.find_first_not_of(" \t\r");
    if (start == std::string::npos) continue;
    if (line[start] == '@') {
      if (!runDirective(line.substr(start), lineNo)) return false;
      continue;
    }
    const auto parsed = tandem::host::parseKeyScript(line);
    if (!parsed.ok) {
      std::fprintf(stderr, "native: script line %d: %s\n", lineNo, parsed.error.c_str());
      return false;
    }
    for (const auto& step : parsed.steps) {
      if (!runStep(step)) return false;
    }
  }
  return true;
}

// --- report ------------------------------------------------------------------

std::string jsonString(const std::string& s) {
  std::string out = "\"";
  for (const char ch : s) {
    const auto c = static_cast<unsigned char>(ch);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += ch;
    } else if (c < 0x20 || c >= 0x7F) {
      char buf[8];
      std::snprintf(buf, sizeof buf, "\\u%04x", c);
      out += buf;
    } else {
      out += ch;
    }
  }
  return out + "\"";
}

std::size_t countLines(const char* needle) {
  std::size_t n = 0;
  for (const auto& l : board.serial.lines) {
    if (l.find(needle) != std::string::npos) ++n;
  }
  return n;
}

void check(bool ok, const std::string& what) {
  if (!ok) failures.push_back(what);
}

}  // namespace

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto value = [&](const char* name) -> std::string {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "native: %s needs a value\n", name);
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "-h" || a == "--help") {
      usage(stdout);
      return 0;
    } else if (a == "--sd") {
      opt.board.sdRoot = value("--sd");
    } else if (a == "--keys") {
      opt.script = value("--keys");
    } else if (a == "--keys-file") {
      const std::string path = value("--keys-file");
      std::ifstream f(path);
      if (!f) {
        std::fprintf(stderr, "native: cannot read %s\n", path.c_str());
        return 2;
      }
      std::stringstream ss;
      ss << f.rdbuf();
      opt.script = ss.str();
    } else if (a == "--content-log") {
      opt.board.contentLogPath = value("--content-log");
    } else if (a == "--serial-log") {
      opt.board.serialLogPath = value("--serial-log");
    } else if (a == "--snap-dir") {
      opt.snapDir = value("--snap-dir");
    } else if (a == "--reset-reason") {
      const int r = resetReasonFor(value("--reset-reason"));
      if (r < 0) {
        std::fprintf(stderr, "native: unknown reset reason\n");
        return 2;
      }
      opt.board.resetReason = r;
    } else if (a == "--boot-id") {
      opt.board.bootId = static_cast<std::uint32_t>(std::strtoul(value("--boot-id").c_str(), nullptr, 16));
    } else if (a == "--start-ms") {
      opt.board.startMs = std::strtoull(value("--start-ms").c_str(), nullptr, 10);
    } else if (a == "--max-virtual-ms") {
      opt.board.maxVirtualMs = std::strtoull(value("--max-virtual-ms").c_str(), nullptr, 10);
    } else if (a == "--hold-ms") {
      opt.holdMs = static_cast<std::uint32_t>(std::strtoul(value("--hold-ms").c_str(), nullptr, 10));
    } else if (a == "--gap-ms") {
      opt.gapMs = static_cast<std::uint32_t>(std::strtoul(value("--gap-ms").c_str(), nullptr, 10));
    } else if (a == "--settle-ms") {
      opt.settleMs = static_cast<std::uint32_t>(std::strtoul(value("--settle-ms").c_str(), nullptr, 10));
    } else if (a == "--no-card") {
      opt.board.cardPresent = false;
    } else if (a == "--host-absent") {
      opt.board.host = native::Host::Absent;
    } else if (a == "--host-stalled") {
      opt.board.host = native::Host::Stalled;
    } else if (a == "--expect-rotation") {
      opt.expectRotation = std::atoi(value("--expect-rotation").c_str());
      if (opt.expectRotation != 0 && opt.expectRotation != 2) {
        std::fprintf(stderr, "native: --expect-rotation is 0 or 2 (the two landscape rotations)\n");
        return 2;
      }
    } else if (a == "--wall-timeout-ms") {
      opt.wallTimeoutMs = static_cast<std::uint32_t>(std::strtoul(value("--wall-timeout-ms").c_str(), nullptr, 10));
    } else if (a == "--tca-cfg") {
      opt.board.tcaCfg = static_cast<std::uint8_t>(std::strtoul(value("--tca-cfg").c_str(), nullptr, 16));
    } else if (a == "--tca-overflow-needs-cfg") {
      opt.board.tcaOverflowNeedsCfg = true;
    } else if (a == "--sdl-loop") {
      opt.sdlLoop = true;
    } else if (a == "--realtime") {
      opt.realtime = true;
    } else if (a == "--echo") {
      opt.board.serialEcho = true;
    } else {
      std::fprintf(stderr, "native: unknown option %s\n", a.c_str());
      usage(stderr);
      return 2;
    }
  }
  if (opt.board.sdRoot.empty()) {
    usage(stderr);
    return 2;
  }

  wallStart = std::chrono::steady_clock::now();
  if (opt.wallTimeoutMs > 0) {
    std::thread([] {
      std::this_thread::sleep_for(std::chrono::milliseconds(opt.wallTimeoutMs));
      std::fprintf(stderr, "native: wall-clock limit of %u ms reached; the firmware is stuck (a loop without delay()?)\n",
                   static_cast<unsigned>(opt.wallTimeoutMs));
      std::_Exit(native::kExitHung);
    }).detach();
  }
  native::configure(opt.board);
  if (opt.sdlLoop) lgfx::Panel_sdl::setup();

  board.heap.accounting = true;
  setup();
  board.heap.accounting = false;
  const bool scriptOk = runScript(opt.script);
  if (!scriptOk) {
    native::closeLogs();
    return 2;
  }
  runFor(opt.settleMs);
  // Idle passes on an unchanging screen must not allocate (CLAUDE.md: no
  // allocation per frame or key); the firmware's loop runs here as it would,
  // for longer than one status-line period (10 s).
  const std::uint64_t allocBefore = board.heap.allocations;
  runFor(kIdleWindowMs);
  const std::uint64_t idleAllocations = board.heap.allocations - allocBefore;
  snaps.push_back(snapshot("final"));
  native::closeLogs();

  const auto wallMs =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - wallStart).count();
  const int width = M5.Display.width();
  const int height = M5.Display.height();
  // The SDL panel must match the device panel's geometry at every rotation;
  // otherwise its sizes say nothing about the device's.
  bool geometryMatches = true;
  {
    const auto r = M5.Display.getRotation();
    for (int rot = 0; rot < 4; ++rot) {
      M5.Display.setRotation(static_cast<std::uint_fast8_t>(rot));
      geometryMatches = geometryMatches && M5.Display.width() == deviceWidth(rot) &&
                        M5.Display.height() == deviceHeight(rot);
    }
    M5.Display.setRotation(r);
  }
  check(geometryMatches, "the SDL panel's size differs from the ADV panel's (M5GFX board data) at some rotation");
  // Every line the host received must be whole: a cut line is what HWCDC
  // delivers after dropping the oldest queued bytes while no host was there.
  std::size_t malformed = 0;
  for (const auto& l : board.serial.lines) {
    if (l.rfind("[tandem] ", 0) != 0) ++malformed;
  }
  check(malformed == 0, std::to_string(malformed) + " serial lines arrived cut or unrecognised");
  check(width == tandem::kScreenWidth && height == tandem::kScreenHeight,
        "display is " + std::to_string(width) + "x" + std::to_string(height) + ", not the engine's 240x135");
  for (const auto& s : snaps) {
    check(s.physicalEqualsLogical, "snap " + s.name + ": the panel shows the frame turned or clipped (taking rotation " +
                                       std::to_string(opt.expectRotation) + " as upright)");
  }
  check(board.safety.nssDrivenLow == 0, "the radio's NSS (G5) was driven low");
  check(board.safety.spiBeginWithoutNss == 0, "SPI.begin() before the radio was deselected");
  check(board.safety.sdBeginWithoutNss == 0, "SD.begin() before the radio was deselected");
  check(board.sd.formatRequests == 0, "an SD format was asked for");
  check(board.sd.escapes == 0, "a path tried to leave the card");
  check(board.tca.eventsUnconfigured == 0, "a key outside the configured keypad was pressed");
  check(idleAllocations == 0, std::to_string(idleAllocations) + " allocations in " +
                                 std::to_string(kIdleWindowMs / 1000) + " s of idle loop passes");

  std::printf("{\n  \"version\": 1,\n  \"ok\": %s,\n", failures.empty() ? "true" : "false");
  std::printf("  \"firmware\": %s,\n", jsonString(tandem::cardputer::kFirmwareVersion).c_str());
  std::printf("  \"virtualMs\": %llu,\n  \"wallMs\": %lld,\n  \"passes\": %llu,\n",
              static_cast<unsigned long long>(board.nowUs / 1000 - opt.board.startMs),
              static_cast<long long>(wallMs), static_cast<unsigned long long>(passes));
  std::printf("  \"display\": { \"width\": %d, \"height\": %d, \"rotation\": %d, \"expectRotation\": %d, "
              "\"sdlGeometryMatchesAdv\": %s },\n",
              width, height, M5.Display.getRotation(), opt.expectRotation, geometryMatches ? "true" : "false");
  std::printf("  \"snaps\": [");
  for (std::size_t i = 0; i < snaps.size(); ++i) {
    const Snap& s = snaps[i];
    std::printf("%s\n    { \"name\": %s, \"logical\": \"%dx%d\", \"physical\": \"%dx%d\", "
                "\"physicalEqualsLogical\": %s, \"footerWarning\": %s, \"fnv1a\": \"%08x\", \"png\": %s }",
                i ? "," : "", jsonString(s.name).c_str(), s.logicalWidth, s.logicalHeight, s.physicalWidth,
                s.physicalHeight, s.physicalEqualsLogical ? "true" : "false", s.footerWarning ? "true" : "false", s.fnv,
                s.png.empty() ? "null" : jsonString(s.png).c_str());
  }
  std::printf("\n  ],\n");
  std::string lastStatus;
  for (const auto& l : board.serial.lines) {
    if (l.rfind("[tandem] status ", 0) == 0) lastStatus = l;
  }
  std::printf("  \"serial\": { \"lines\": %zu, \"statusLines\": %zu, \"malformedLines\": %zu, "
              "\"keyboardOverflows\": %zu, \"keyboardResets\": %zu, \"sdMountFailed\": %zu, \"bytesRefused\": %u, "
              "\"bytesDroppedOldest\": %u, \"stillQueued\": %zu,\n    \"lastStatus\": %s },\n",
              board.serial.lines.size(), countLines("[tandem] status "), malformed, countLines("keyboard FIFO overflowed"),
              countLines("keyboard controller set up again"), countLines("SD mount failed"), board.serial.bytesRefused,
              board.serial.bytesDroppedOldest, board.serial.ring.size(), jsonString(lastStatus).c_str());
  std::printf("  \"keyboard\": { \"queued\": %u, \"lost\": %u, \"unconfigured\": %u, \"configureWrites\": %u, "
              "\"i2cReads\": %u, \"libraryReaderStarted\": %s },\n",
              board.tca.eventsQueued, board.tca.eventsLost, board.tca.eventsUnconfigured, board.tca.configureWrites,
              board.tca.reads, board.keyboardLibraryStarted ? "true" : "false");
  std::printf("  \"sd\": { \"mounts\": %u, \"mountFailures\": %u, \"beginWhileMounted\": %u, \"formatRequests\": %u, "
              "\"opens\": %u, \"failedOps\": %u, \"escapes\": %u, \"packageOpens\": %u, \"roleTomlOpens\": %u, "
              "\"adventureOpens\": %u },\n",
              board.sd.mounts, board.sd.mountFailures, board.sd.beginWhileMounted, board.sd.formatRequests,
              board.sd.opens, board.sd.failedOps, board.sd.escapes, board.sd.packageOpens, board.sd.roleTomlOpens,
              board.sd.adventureOpens);
  std::printf("  \"safety\": { \"nssDrivenLow\": %u, \"spiBeginWithoutNss\": %u, \"sdBeginWithoutNss\": %u },\n",
              board.safety.nssDrivenLow, board.safety.spiBeginWithoutNss, board.safety.sdBeginWithoutNss);
  std::printf("  \"heap\": { \"model\": \"operator new accounting, no fragmentation\", \"live\": %zu, \"peak\": %zu, "
              "\"allocations\": %llu, \"idleAllocations\": %llu },\n",
              board.heap.live, board.heap.peak, static_cast<unsigned long long>(board.heap.allocations),
              static_cast<unsigned long long>(idleAllocations));
  std::printf("  \"failures\": [");
  for (std::size_t i = 0; i < failures.size(); ++i) {
    std::printf("%s%s", i ? ", " : "", jsonString(failures[i]).c_str());
  }
  std::printf("]\n}\n");
  if (opt.sdlLoop) lgfx::Panel_sdl::close();
  return failures.empty() ? 0 : 1;
}

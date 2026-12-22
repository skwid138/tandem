// tandem-fw-native-test: the test build (env:cardputer-test: main.cpp inside
// src/test_hooks/test_main.cpp, with the serial test protocol) on the
// virtual board, with the board's USB serial port bridged to a host: this
// process's stdin and stdout. A host speaks the test
// protocol (docs/research/test-build.md) to it as it would to a device, and
// sees the status lines too. NATIVE evidence only.
//
// Time: virtual time advances only in delay() (the firmware's loop ends in
// delay(5)). A host talks in real time, so the bridge paces the loop:
// with --pace F, virtual time runs at most F times as fast as the wall clock
// (it sleeps when virtual time gets ahead; computation itself takes no
// virtual time, so a slow pass lets virtual time fall behind instead).
// F = 1 (the default) is the device's speed; --pace 0 runs free, at
// thousands of times real time, so the 10 s status period passes many times
// a second. The firmware's own `ms=` values are virtual milliseconds.
//
// Resets: esp_restart() (the protocol's `reset`) boots the device again:
// this process re-executes itself on the same card, with reset reason sw
// and the next boot id, keeping its stdin/stdout, so the host's
// connection survives as a USB console would [?: whether the device's USB
// Serial/JTAG connection survives a software reset is HW]. A new process
// is a cold board: RAM, the keyboard controller and the virtual clock
// start over; the card does not.
//
// Heap: as in tandem-fw-native (run.cpp), the board counts the firmware's
// operator new/delete only while setup() and the loop run, so `mem` and the
// status lines report the firmware's own live heap in the board's model (no
// fragmentation, not the ESP heap).
//
// `@tandem <id> native`: a verb only this bridge has. It never reaches the
// firmware (the device has no such verb, and the firmware's protocol and
// lines are untouched): the bridge answers it between loop passes with what
// only the virtual board knows, in one line,
//   [tandem] test <id> ok native panel=<hex16> panel_w= panel_h= live_n=
//     live_b= allocs= heap_total= heap_free= pkg_opens= toml_opens= adv_opens=
// panel=: the protocol's frame hash (FNV-1a 64, each pixel's low byte first)
// over what the panel shows, read back from M5GFX's panel at rotation 0 (the
// landscape main.cpp sets, taken as upright as run.cpp's snapshots take it).
// A host compares it with `frame`'s hash= to see the frame reached the panel:
// `frame` and `dump` hash the engine's buffer, not the panel. live_n= live
// blocks, live_b= live bytes, allocs= allocations since this boot, in the
// board's count; heap_free= is heap_total= minus live_b=. pkg_opens=,
// toml_opens=, adv_opens=: this boot's opens of role packages (*.tpk), role
// TOML files and adventure.toml on the card (board/native_vfs.cpp), the
// evidence of which role reader ran. card=: out, in (not mounted, or a stale
// mount) or mounted. `@tandem <id> native <action>` changes the board first
// (nativeAction below: the card pulled or put back, content read and save
// write faults); an unknown action answers `err native bad-action`.
//
// Faults: --power-cut-on-save N ends the process like a power cut (exit 77)
// right after the N-th (0-based) truncating open of a save in this boot,
// before a byte of the new record is written (board/native_vfs.cpp). A
// `reset` doesn't carry it to the next boot.
//
// Exit codes: 0 the host went away (end of input) or SIGINT/SIGTERM,
// 2 usage, 4 too many boots (a reset loop), 77 a --power-cut-on-save cut.

#include <poll.h>
#include <unistd.h>

#include <M5Cardputer.h>

#include <cctype>
#include <cerrno>
#include <chrono>
#include <climits>  // PATH_MAX, which macOS's headers happen to bring in anyway
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "virtual_board.hpp"

// The firmware's setup() (main.cpp), and test_main.cpp's loop wrapper,
// which Arduino's loop task calls on the device (-Wl,--wrap=_Z4loopv).
void setup();
void testHooksLoop() asm("__wrap__Z4loopv");

namespace {

using native::board;

struct Options {
  native::BoardConfig board;
  bool stdio = false;
  double pace = 1.0;
  int bootCount = 1;
  int maxBoots = 50;
  int powerCutOnSave = -1;  // this boot only
};

Options opt;
std::string selfPath;
std::vector<std::string> passThrough;  // options every boot keeps
int inFd = -1;
int outFd = -1;
volatile std::sig_atomic_t stopRequested = 0;
std::uint64_t bytesIn = 0;
std::uint64_t bytesOut = 0;
std::uint64_t bytesDropped = 0;

void usage(std::FILE* out) {
  std::fprintf(out,
               "usage: tandem-fw-native-test --sd <dir> --serial-stdio\n"
               "         [--pace <factor>] [--serial-log <path>] [--reset-reason <name>] [--boot-id <hex>]\n"
               "         [--no-card] [--max-boots <n>] [--power-cut-on-save <n>] [--content-log <path>]\n"
               "  Runs the test build (src/test_hooks + main.cpp) on a virtual Cardputer ADV whose SD card\n"
               "  is <dir>, with its USB serial port on stdin/stdout. --pace: virtual time runs at most\n"
               "  <factor> times the wall clock (default 1; 0 runs free). `reset` boots again in this\n"
               "  process's place.\n"
               "  --power-cut-on-save: cut the power (exit 77) at this boot's n-th (0-based) truncating\n"
               "  open of a save, before the new record is written. --content-log: append every open of a\n"
               "  content file on the card (\"<boot id> pkg|toml|adv <path>\"), across boots.\n");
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

void onSignal(int) { stopRequested = 1; }

// The port's bytes to the host. On stdout a write blocks while the host
// doesn't read, as a pipe does; if the host made stdout non-blocking, bytes
// it can't take now are dropped and counted, as a device's port drops them
// with nobody reading.
void writeToHost(const char* data, std::size_t size) {
  while (size > 0) {
    const ssize_t n = ::write(outFd, data, size);
    if (n > 0) {
      bytesOut += static_cast<std::uint64_t>(n);
      data += n;
      size -= static_cast<std::size_t>(n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      bytesDropped += size;
      return;
    } else {
      stopRequested = 1;  // the host is gone (EPIPE)
      return;
    }
  }
}

// The firmware's output, a line at a time, so the bridge's own replies
// (`native`) go out between whole lines. Every line the firmware writes ends
// in \n; a partial line waits for the rest (flushPendingOutput sends it
// before a reboot or an exit).
std::string pendingOutput;
std::string bridgeReplies;  // `native` replies waiting for the firmware's partial line

void sendToHost(const char* data, std::size_t size) {
  for (std::size_t i = 0; i < size; ++i) {
    pendingOutput.push_back(data[i]);
    if (data[i] == '\n') {
      writeToHost(pendingOutput.data(), pendingOutput.size());
      pendingOutput.clear();
      if (!bridgeReplies.empty()) {
        writeToHost(bridgeReplies.data(), bridgeReplies.size());
        bridgeReplies.clear();
      }
    }
  }
}

void flushPendingOutput() {
  if (!pendingOutput.empty()) {
    writeToHost(pendingOutput.data(), pendingOutput.size());
    pendingOutput.clear();
  }
  if (!bridgeReplies.empty()) {
    writeToHost(bridgeReplies.data(), bridgeReplies.size());
    bridgeReplies.clear();
  }
}

// --- `native`, the bridge's own verb (see the top of this file) ---------------

// Whether a command line so far can still become `@tandem <id> native
// [<action>]`, the id 1 to 8 digits as the firmware's parser takes it: 0 no,
// 1 maybe (keep holding it), 2 it is, whole (its id in *id, its action, if
// any, in *args). An action is lower-case letters, digits, '-' and spaces,
// at most kMaxArgs characters.
constexpr std::size_t kMaxArgs = 40;

int matchNative(const std::string& line, std::string* id, std::string* args) {
  static const std::string kHead = "@tandem ";
  static const std::string kVerb = " native";
  if (line.size() <= kHead.size()) return kHead.compare(0, line.size(), line) == 0 ? 1 : 0;
  if (line.compare(0, kHead.size(), kHead) != 0) return 0;
  std::size_t i = kHead.size();
  while (i < line.size() && std::isdigit(static_cast<unsigned char>(line[i]))) ++i;
  const std::size_t idLength = i - kHead.size();
  if (idLength > 8) return 0;
  if (i == line.size()) return 1;  // still in the id
  if (idLength == 0) return 0;
  const std::size_t rest = line.size() - i;
  if (rest < kVerb.size()) return line.compare(i, rest, kVerb, 0, rest) == 0 ? 1 : 0;
  if (line.compare(i, kVerb.size(), kVerb) != 0) return 0;
  const std::size_t at = i + kVerb.size();
  if (at < line.size()) {
    if (line[at] != ' ' || line.size() - at - 1 > kMaxArgs) return 0;
    for (std::size_t k = at + 1; k < line.size(); ++k) {
      const char c = line[k];
      if (!(std::islower(static_cast<unsigned char>(c)) || std::isdigit(static_cast<unsigned char>(c)) || c == '-' ||
            c == ' ')) {
        return 0;
      }
    }
  }
  *id = line.substr(kHead.size(), idLength);
  *args = at < line.size() ? line.substr(at + 1) : std::string();
  return 2;
}

// A `native` action: changes the virtual board (the card, its faults) before
// the reply. False: not an action this bridge knows (the reply is `err`).
//   card-out / card-in        pull the card / put it back (stale until the
//                             firmware mounts it again)
//   content-read-errors <n>   the next n reads of a content file fail (EIO)
//   role-read-errors <n>      the same, role files only (*.tpk, a role's TOML)
//   save-write-errors <n>     the next n writes of a save fail (EIO)
//   save-read-errors <n>      the next n opens of a save for reading fail
bool nativeAction(const std::string& args) {
  if (args.empty()) return true;
  if (args == "card-out" || args == "card-in") {
    native::setCardPresent(args == "card-in");
    return true;
  }
  const std::size_t space = args.find(' ');
  if (space == std::string::npos) return false;
  const std::string name = args.substr(0, space);
  const std::string value = args.substr(space + 1);
  if (value.empty() || value.size() > 6 || value.find_first_not_of("0123456789") != std::string::npos) return false;
  const auto n = static_cast<std::uint32_t>(std::stoul(value));
  if (name == "content-read-errors") {
    board.sd.contentReadErrorsLeft = n;
  } else if (name == "role-read-errors") {
    board.sd.roleReadErrorsLeft = n;
  } else if (name == "save-write-errors") {
    board.sd.saveWriteErrorsLeft = n;
  } else if (name == "save-read-errors") {
    board.sd.saveReadErrorsLeft = n;
  } else {
    return false;
  }
  return true;
}

std::uint64_t panelHash(int* width, int* height) {
  auto& d = M5.Display;
  const int rotation = d.getRotation();
  d.setRotation(0);
  *width = d.width();
  *height = d.height();
  std::vector<lgfx::rgb565_t> pixels(static_cast<std::size_t>(*width) * static_cast<std::size_t>(*height));
  d.readRect(0, 0, *width, *height, pixels.data());
  d.setRotation(static_cast<std::uint_fast8_t>(rotation));
  std::uint64_t h = 0xCBF29CE484222325ull;
  for (const auto& p : pixels) {
    h = (h ^ (p.raw & 0xFFu)) * 0x100000001B3ull;
    h = (h ^ (p.raw >> 8)) * 0x100000001B3ull;
  }
  return h;
}

void answerNative(const std::string& id, const std::string& args) {
  if (!nativeAction(args)) {
    char line[96];
    std::snprintf(line, sizeof line, "[tandem] test %s err native bad-action\n", id.c_str());
    if (pendingOutput.empty()) {
      writeToHost(line, std::strlen(line));
    } else {
      bridgeReplies += line;
    }
    return;
  }
  int width = 0;
  int height = 0;
  const std::uint64_t panel = panelHash(&width, &height);
  const auto& h = board.heap;
  // About 235 bytes at the widest counts: room to spare, so no field is ever cut.
  char line[384];
  std::snprintf(line, sizeof line,
                "[tandem] test %s ok native panel=%016llx panel_w=%d panel_h=%d live_n=%llu live_b=%llu "
                "allocs=%llu heap_total=%llu heap_free=%llu pkg_opens=%u toml_opens=%u adv_opens=%u card=%s\n",
                id.c_str(), static_cast<unsigned long long>(panel), width, height,
                static_cast<unsigned long long>(h.allocations - h.frees), static_cast<unsigned long long>(h.live),
                static_cast<unsigned long long>(h.allocations), static_cast<unsigned long long>(h.budget),
                static_cast<unsigned long long>(h.live < h.budget ? h.budget - h.live : 0), board.sd.packageOpens,
                board.sd.roleTomlOpens, board.sd.adventureOpens,
                !board.sd.present                                     ? "out"
                : board.sd.mounted && board.sd.mountGeneration == board.sd.cardGeneration ? "mounted"
                                                                      : "in");
  if (pendingOutput.empty()) {
    writeToHost(line, std::strlen(line));
  } else {
    bridgeReplies += line;  // after the firmware's line in progress
  }
}

// The host's bytes to the firmware, except a whole `native` line. A line that
// starts with '@' is held only while it can still be `native`, and never past
// the read that brought it: at the first byte that rules `native` out, or at
// the end of that read (flushHeldLine), it goes on to the firmware unchanged,
// before the next loop pass, as it would have without the hold. So every other
// command, a cut one included, reaches the firmware as the host sent it and
// when (the firmware's stale-line rule sees the same gaps). A `native` line
// split across two reads goes on to the firmware, which answers `err`.
std::string heldLine;
bool atLineStart = true;
bool swallowLf = false;  // a `native` line ended in CR: its LF is part of it

void hostByte(std::uint8_t byte) {
  if (!heldLine.empty()) {
    std::string id;
    std::string args;
    if (byte == '\n' || byte == '\r') {
      if (matchNative(heldLine, &id, &args) == 2) {
        answerNative(id, args);
        heldLine.clear();
        atLineStart = true;
        swallowLf = byte == '\r';
        return;
      }
      for (const char c : heldLine) native::serialInject(static_cast<std::uint8_t>(c));
      heldLine.clear();
      native::serialInject(byte);
      atLineStart = true;
      return;
    }
    heldLine.push_back(static_cast<char>(byte));
    if (matchNative(heldLine, &id, &args) == 0) {
      for (const char c : heldLine) native::serialInject(static_cast<std::uint8_t>(c));
      heldLine.clear();
      atLineStart = false;
    }
    return;
  }
  if (swallowLf) {
    swallowLf = false;
    if (byte == '\n') return;
  }
  if (atLineStart && byte == '@') {
    heldLine.push_back('@');
    return;
  }
  native::serialInject(byte);
  atLineStart = byte == '\n' || byte == '\r';
}

void flushHeldLine() {
  if (heldLine.empty()) return;
  for (const char c : heldLine) native::serialInject(static_cast<std::uint8_t>(c));
  heldLine.clear();
  atLineStart = false;
}

// Moves what the host sent into the port's receive queue. Waits up to
// timeoutMs for the first byte. False once the host has gone away.
bool pumpInput(int timeoutMs) {
  pollfd p{inFd, POLLIN, 0};
  const int ready = ::poll(&p, 1, timeoutMs);
  if (ready <= 0) return true;
  if ((p.revents & (POLLIN | POLLHUP)) == 0) return true;
  char buf[4096];
  const ssize_t n = ::read(inFd, buf, sizeof buf);
  if (n == 0) return false;  // end of input: the host closed stdin
  if (n < 0) return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK || errno == EIO;
  bytesIn += static_cast<std::uint64_t>(n);
  for (ssize_t i = 0; i < n; ++i) hostByte(static_cast<std::uint8_t>(buf[i]));
  flushHeldLine();
  return true;
}

std::uint32_t nextBootId(std::uint32_t id) { return id * 1664525u + 1013904223u; }

// esp_restart(): the same device boots again (see the top of this file).
[[noreturn]] void rebootInPlace() {
  if (opt.bootCount >= opt.maxBoots) {
    std::fprintf(stderr, "native: %d boots; stopping (a reset loop?)\n", opt.bootCount);
    std::_Exit(native::kExitHung);
  }
  std::vector<std::string> args = passThrough;
  char id[16];
  std::snprintf(id, sizeof id, "%08x", static_cast<unsigned>(nextBootId(opt.board.bootId)));
  args.insert(args.end(), {"--reset-reason", "sw", "--boot-id", id, "--boot-count", std::to_string(opt.bootCount + 1)});
  std::vector<char*> argv;
  argv.push_back(const_cast<char*>(selfPath.c_str()));
  for (auto& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);
  flushPendingOutput();
  std::fprintf(stderr, "native: boot %d: software reset, booting again\n", opt.bootCount);
  ::execv(selfPath.c_str(), argv.data());
  std::fprintf(stderr, "native: cannot boot again (execv %s: %s)\n", selfPath.c_str(), std::strerror(errno));
  std::_Exit(native::kExitSoftwareReset);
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
    // Options a reset passes on unchanged; the boot's own are set again.
    auto keep = [&](const std::string& v) { passThrough.insert(passThrough.end(), {a, v}); };
    if (a == "-h" || a == "--help") {
      usage(stdout);
      return 0;
    } else if (a == "--sd") {
      opt.board.sdRoot = value("--sd");
      keep(opt.board.sdRoot);
    } else if (a == "--serial-stdio") {
      opt.stdio = true;
      passThrough.push_back(a);
    } else if (a == "--pace") {
      const std::string v = value("--pace");
      opt.pace = std::strtod(v.c_str(), nullptr);
      if (opt.pace < 0) {
        std::fprintf(stderr, "native: --pace is 0 (free) or a positive factor\n");
        return 2;
      }
      keep(v);
    } else if (a == "--serial-log") {
      opt.board.serialLogPath = value("--serial-log");
      keep(opt.board.serialLogPath);
    } else if (a == "--content-log") {
      opt.board.contentLogPath = value("--content-log");
      keep(opt.board.contentLogPath);
    } else if (a == "--reset-reason") {
      const int r = resetReasonFor(value("--reset-reason"));
      if (r < 0) {
        std::fprintf(stderr, "native: unknown reset reason\n");
        return 2;
      }
      opt.board.resetReason = r;
    } else if (a == "--boot-id") {
      opt.board.bootId = static_cast<std::uint32_t>(std::strtoul(value("--boot-id").c_str(), nullptr, 16));
    } else if (a == "--boot-count") {
      opt.bootCount = std::atoi(value("--boot-count").c_str());
    } else if (a == "--no-card") {
      opt.board.cardPresent = false;
      passThrough.push_back(a);
    } else if (a == "--power-cut-on-save") {
      const std::string v = value("--power-cut-on-save");
      char* end = nullptr;
      const long n = std::strtol(v.c_str(), &end, 10);
      if (v.empty() || *end != '\0' || n < 0 || n > 1000000) {
        std::fprintf(stderr, "native: --power-cut-on-save takes a save number from 0\n");
        return 2;
      }
      opt.powerCutOnSave = static_cast<int>(n);
    } else if (a == "--max-boots") {
      const std::string v = value("--max-boots");
      opt.maxBoots = std::atoi(v.c_str());
      keep(v);
    } else {
      std::fprintf(stderr, "native: unknown option %s\n", a.c_str());
      usage(stderr);
      return 2;
    }
  }
  if (opt.board.sdRoot.empty() || !opt.stdio) {
    usage(stderr);
    return 2;
  }
  char resolved[PATH_MAX];
  if (::realpath(argv[0], resolved) == nullptr) {
    std::fprintf(stderr, "native: cannot resolve my own path %s (run me by a path)\n", argv[0]);
    return 2;
  }
  selfPath = resolved;

  std::signal(SIGPIPE, SIG_IGN);
  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);
  inFd = STDIN_FILENO;
  outFd = STDOUT_FILENO;

  // A session lasts as long as the host wants it: no virtual-time limit.
  opt.board.maxVirtualMs = ~0ull / 2000;
  opt.board.serialLogAppend = opt.bootCount > 1;
  native::configure(opt.board);
  board.serialOut = sendToHost;
  board.onRestart = rebootInPlace;
  board.sd.powerCutOnSaveOpen = opt.powerCutOnSave;

  const auto wallStart = std::chrono::steady_clock::now();
  const std::uint64_t virtualStartUs = board.nowUs;
  // Only the firmware's allocations count (see the top of this file).
  board.heap.accounting = true;
  setup();
  board.heap.accounting = false;
  std::uint64_t passes = 0;
  bool hostHere = true;
  while (!stopRequested && hostHere) {
    hostHere = pumpInput(0);
    board.heap.accounting = true;
    testHooksLoop();  // ends in delay(5): the virtual clock moves on
    board.heap.accounting = false;
    ++passes;
    if (opt.pace > 0) {
      const auto due = wallStart + std::chrono::microseconds(static_cast<std::int64_t>(
                                       static_cast<double>(board.nowUs - virtualStartUs) / opt.pace));
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(due - std::chrono::steady_clock::now());
      if (left.count() > 0 && hostHere) hostHere = pumpInput(static_cast<int>(left.count()));
      std::this_thread::sleep_until(due);
    }
  }
  flushPendingOutput();
  native::closeLogs();
  const auto wallMs =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - wallStart).count();
  std::fprintf(stderr,
               "{\"version\": 1, \"evidence\": \"NATIVE\", \"boot\": %d, \"passes\": %llu, \"virtualMs\": %llu, "
               "\"wallMs\": %lld, \"bytesIn\": %llu, \"bytesOut\": %llu, \"bytesDropped\": %llu, \"end\": \"%s\"}\n",
               opt.bootCount, static_cast<unsigned long long>(passes),
               static_cast<unsigned long long>((board.nowUs - virtualStartUs) / 1000), static_cast<long long>(wallMs),
               static_cast<unsigned long long>(bytesIn), static_cast<unsigned long long>(bytesOut),
               static_cast<unsigned long long>(bytesDropped), stopRequested ? "signal" : "end of input");
  return 0;
}

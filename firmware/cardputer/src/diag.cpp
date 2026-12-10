#if defined(TANDEM_DIAG)

#include "diag.hpp"

#include <Arduino.h>

#include <cstdio>

namespace tandem::cardputer {

std::string runSdSelfTest(Storage& saves) {
  // Two alternating files, like ADR-0004's save slots, each written several
  // times with different content and read back after every write.
  constexpr int kRounds = 6;
  constexpr std::size_t kBytes = 2048;
  int ok = 0;
  std::uint32_t worstWriteMs = 0;
  std::uint32_t worstReadMs = 0;
  std::string data(kBytes, '\0');
  for (int round = 0; round < kRounds; ++round) {
    for (std::size_t i = 0; i < kBytes; ++i) {
      data[i] = static_cast<char>('a' + (i * 7 + static_cast<std::size_t>(round)) % 26);
    }
    const std::string path = "slot" + std::to_string(round % 2) + "/selftest.sav";
    const std::uint32_t t0 = millis();
    const bool written = saves.write(path, data);
    const std::uint32_t t1 = millis();
    const ReadResult back = saves.read(path, kBytes);
    const std::uint32_t t2 = millis();
    if (written && back.ok() && back.data == data) ++ok;
    if (t1 - t0 > worstWriteMs) worstWriteMs = t1 - t0;
    if (t2 - t1 > worstReadMs) worstReadMs = t2 - t1;
  }
  char line[96];
  std::snprintf(line, sizeof line, "SD self-test %d/%d ok\n2 KB write <= %u ms, read <= %u ms\n", ok, kRounds,
                static_cast<unsigned>(worstWriteMs), static_cast<unsigned>(worstReadMs));
  return line;
}

std::string describeKey(const KeyEvent& event) {
  char buf[40];
  switch (event.key) {
    case Key::Character:
      std::snprintf(buf, sizeof buf, "Character '%c' (0x%02X)", event.ch, static_cast<unsigned>(event.ch));
      return buf;
    case Key::Enter: return "Enter";
    case Key::Backspace: return "Backspace";
    case Key::Escape: return "Escape";
    case Key::Tab: return "Tab";
    case Key::Up: return "Up";
    case Key::Down: return "Down";
    case Key::Left: return "Left";
    case Key::Right: return "Right";
  }
  return "?";
}

}  // namespace tandem::cardputer

#endif  // TANDEM_DIAG

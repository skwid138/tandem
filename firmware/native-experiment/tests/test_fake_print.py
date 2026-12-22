"""The HWCDC fake (fakes/Arduino.h) has Arduino's text and integer print/println
overloads, so a firmware change that adds a Serial.print() still builds natively.

Each overload is compiled into a small program with the firmware's own warning
flags (-Werror included), against the fake's header and a capturing write(); the
program's bytes are compared with Arduino-ESP32's Print behaviour. Needs a host
C++ compiler: $CXX, else c++.
"""

import os
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
FAKES = os.path.join(HERE, "..", "fakes")

PROGRAM = r"""
#include <Arduino.h>

#include <cstdio>
#include <string>

static std::string sent;
HWCDC HWCDCSerial;
std::size_t HWCDC::write(const std::uint8_t* data, std::size_t size) {
  sent.append(reinterpret_cast<const char*>(data), size);
  return size;
}

int main() {
  std::size_t n = 0;
  n += Serial.print("");
  n += Serial.print("text|");
  n += Serial.print('c');
  n += Serial.print('|');
  n += Serial.print(-42);
  n += Serial.print('|');
  n += Serial.print(-1, HEX);
  n += Serial.print('|');
  n += Serial.print(255u, HEX);
  n += Serial.print('|');
  n += Serial.print(5, BIN);
  n += Serial.print('|');
  n += Serial.print(64, OCT);
  n += Serial.print('|');
  n += Serial.print(static_cast<unsigned char>(200));
  n += Serial.print('|');
  n += Serial.print(static_cast<unsigned char>('A'), 0);
  n += Serial.print('|');
  n += Serial.print(65u, 0);
  n += Serial.print('|');
  n += Serial.print(-7, 0);
  n += Serial.print('|');
  n += Serial.print(35, 36);
  n += Serial.print('|');
  n += Serial.print(20, 272);
  n += Serial.print('|');
  n += Serial.print(123456L);
  n += Serial.print('|');
  n += Serial.print(4000000000UL);
  n += Serial.print('|');
  n += Serial.print(-9223372036854775807LL - 1);
  n += Serial.print('|');
  n += Serial.print(18446744073709551615ULL, HEX);
  n += Serial.print('|');
  n += Serial.println();
  n += Serial.println('x');
  n += Serial.println(-3);
  n += Serial.println(3u, HEX);
  n += Serial.println(static_cast<unsigned char>(9), BIN);
  n += Serial.println(-4L);
  n += Serial.println(4UL, OCT);
  n += Serial.println(-5LL);
  n += Serial.println(5ULL);
  std::printf("%zu\n", n);
  std::fwrite(sent.data(), 1, sent.size(), stdout);
  return 0;
}
"""

# Print's behaviour (Arduino-ESP32 3.3, Print.cpp): an unsigned value in base 0 is sent as
# its low byte; any other base is cut to 8 bits (272 is 16) and one below 2 is decimal;
# only base 10 gives a negative number a sign, so -7 in base 0 is int's 32 bits in decimal.
# println(const char*) is the board's own (board/virtual_board.cpp), not linked here.
EXPECTED = ("text|c|-42|FFFFFFFF|FF|101|100|200|A|A|4294967289|Z|14|123456|4000000000|"
            "-9223372036854775808|FFFFFFFFFFFFFFFF|"
            "\r\nx\r\n-3\r\n3\r\n1001\r\n-4\r\n4\r\n-5\r\n5\r\n")


class PrintOverloads(unittest.TestCase):
    def test_each_overload_builds_and_sends_what_arduino_sends(self):
        cxx = os.environ.get("CXX") or shutil.which("c++")
        self.assertTrue(cxx, "no host C++ compiler ($CXX or c++)")
        with tempfile.TemporaryDirectory() as work:
            src = os.path.join(work, "print_use.cpp")
            exe = os.path.join(work, "print_use")
            with open(src, "w", encoding="utf-8") as f:
                f.write(PROGRAM)
            # The firmware's flags (CMakeLists.txt, firmware_native), so the overloads
            # build wherever the firmware's own code includes the header.
            build = subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Wshadow", "-Werror", "-fno-exceptions",
                                    "-I", FAKES, src, "-o", exe], capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([exe], capture_output=True)
        self.assertEqual(run.returncode, 0)
        count, _, sent = run.stdout.decode("latin-1").partition("\n")
        self.assertEqual(sent, EXPECTED)
        self.assertEqual(int(count), len(EXPECTED))


if __name__ == "__main__":
    unittest.main()

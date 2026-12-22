// The test build's link-time seams, natively.
//
// On the device, env:cardputer-test links with GNU ld's -Wl,--wrap=<symbol>
// for four functions (platformio.ini). Every call to a wrapped function from
// another object file then goes to __wrap_<symbol>, which
// src/test_hooks/test_main.cpp defines, and __wrap_<symbol> reaches the
// original as __real_<symbol>. macOS's ld64 has no --wrap. So the native
// build (CMakeLists.txt, tandem-fw-native-test) does the same thing in two
// steps, without touching test_main.cpp or the firmware sources:
//
// - The caller's file is compiled with the wrapped name redefined, for
//   example drainKeyEvents=native_wrap_drainKeyEvents for keyboard.cpp. The
//   declaration in the header and the call both get the new name, so the
//   call lands in the native_wrap_* function below.
// - That function calls test_main.cpp's __wrap_ function by its exact
//   symbol name (an asm label, as test_main.cpp itself names it). The
//   __real_ symbol test_main.cpp calls back is defined here too, as a call
//   to the original function. This file sees the original names, because
//   it is compiled without the renames.
//
// What differs from the device's link (docs/research/native-test-build.md):
// - the renames act on the source of exactly the callers listed in
//   CMakeLists.txt. --wrap acts on every undefined reference in the link:
//   a new caller in another file would be wrapped on the device and not
//   here;
// - loop() is not renamed. The harness (bridge.cpp) calls __wrap__Z4loopv
//   where Arduino's loop task would call loop().

#include <initializer_list>

#include "screen.hpp"
#include "tandem/framebuffer.hpp"
#include "tca8418.hpp"

using tandem::Framebuffer;
using tandem::cardputer::Drained;
using tandem::cardputer::Tca8418Bus;

// test_main.cpp's wrappers, by the symbol names the device's --wrap gives them.
Drained testHooksDrainKeyEvents(Tca8418Bus& bus) asm("__wrap__ZN6tandem9cardputer14drainKeyEventsERNS0_10Tca8418BusE");
void testHooksShowMessage(const char* title, std::initializer_list<const char*> lines) asm(
    "__wrap__ZN6tandem9cardputer11showMessageEPKcSt16initializer_listIS2_E");
void testHooksPresentFrame(const Framebuffer& frame) asm("__wrap__ZN6tandem9cardputer12presentFrameERKNS_11FramebufferE");

// The originals, under the names test_main.cpp calls them by.
Drained realDrainKeyEvents(Tca8418Bus& bus) asm("__real__ZN6tandem9cardputer14drainKeyEventsERNS0_10Tca8418BusE");
Drained realDrainKeyEvents(Tca8418Bus& bus) { return tandem::cardputer::drainKeyEvents(bus); }

void realShowMessage(const char* title, std::initializer_list<const char*> lines) asm(
    "__real__ZN6tandem9cardputer11showMessageEPKcSt16initializer_listIS2_E");
void realShowMessage(const char* title, std::initializer_list<const char*> lines) {
  tandem::cardputer::showMessage(title, lines);
}

void realPresentFrame(const Framebuffer& frame) asm("__real__ZN6tandem9cardputer12presentFrameERKNS_11FramebufferE");
void realPresentFrame(const Framebuffer& frame) { tandem::cardputer::presentFrame(frame); }

namespace tandem::cardputer {

// Where the renamed calls land (keyboard.cpp; main.cpp inside test_main.cpp).
Drained native_wrap_drainKeyEvents(Tca8418Bus& bus);
void native_wrap_showMessage(const char* title, std::initializer_list<const char*> lines);
void native_wrap_presentFrame(const Framebuffer& frame);

Drained native_wrap_drainKeyEvents(Tca8418Bus& bus) { return testHooksDrainKeyEvents(bus); }
void native_wrap_showMessage(const char* title, std::initializer_list<const char*> lines) {
  testHooksShowMessage(title, lines);
}
void native_wrap_presentFrame(const Framebuffer& frame) { testHooksPresentFrame(frame); }

}  // namespace tandem::cardputer

// ESP-IDF's linker script symbol for the start of the heap, which `mem`
// reports as heap_start. Natively it is an ordinary variable: its address is
// a host address and says nothing about the device's memory layout.
extern "C" {
char _heap_start = 0;
}

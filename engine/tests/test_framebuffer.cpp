#include <doctest.h>

#include "tandem/framebuffer.hpp"

using tandem::Framebuffer;
using tandem::rgb565;

TEST_CASE("the framebuffer matches the Cardputer display") {
  Framebuffer frame;
  CHECK(frame.width() == 240);
  CHECK(frame.height() == 135);
}

TEST_CASE("rgb565 packs 5-6-5 bits") {
  CHECK(rgb565(255, 255, 255) == 0xFFFF);
  CHECK(rgb565(255, 0, 0) == 0xF800);
  CHECK(rgb565(0, 255, 0) == 0x07E0);
  CHECK(rgb565(0, 0, 255) == 0x001F);
}

TEST_CASE("pixels outside the screen are ignored on write and black on read") {
  Framebuffer frame;
  frame.fill(rgb565(255, 255, 255));
  frame.setPixel(-1, 0, 0x1234);
  frame.setPixel(240, 0, 0x1234);
  frame.setPixel(0, 135, 0x1234);
  CHECK(frame.pixel(0, 0) == 0xFFFF);
  CHECK(frame.pixel(239, 134) == 0xFFFF);
  CHECK(frame.pixel(-1, 0) == 0);
  CHECK(frame.pixel(0, 135) == 0);
}

TEST_CASE("setPixel writes exactly one pixel") {
  Framebuffer frame;
  frame.setPixel(10, 20, 0xABCD);
  CHECK(frame.pixel(10, 20) == 0xABCD);
  CHECK(frame.pixel(11, 20) == 0);
  CHECK(frame.pixel(10, 21) == 0);
}

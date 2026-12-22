# PlatformIO extra script (pre), env:cardputer-test only, listed before every
# other script so their targets use the name: the test build's files are
# tandem-test.elf, .map and .bin instead of firmware.*, so no step that copies,
# merges or installs firmware.bin can pick up a test image. post_build.py
# fails a test build whose image is still named firmware.bin.
# docs/research/test-build.md.

Import("env")  # noqa: F821  (provided by SCons)

env.Replace(PROGNAME="tandem-test")  # noqa: F821

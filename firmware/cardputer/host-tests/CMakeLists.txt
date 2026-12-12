# Host tests for the Cardputer firmware's portable parts (key translation, SD
# paths, the POSIX storage the firmware uses on the SD card, status lines).
# They need no Arduino or M5Stack code and no device. Standalone, so the
# firmware branch does not touch the root CMakeLists.txt:
#
#   cmake -S firmware/cardputer/host-tests -B build-fw-tests
#   cmake --build build-fw-tests -j
#   ctest --test-dir build-fw-tests --output-on-failure

cmake_minimum_required(VERSION 3.20)
project(tandem_firmware_host_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
set(FW_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../src)

enable_testing()

# The firmware's pure sources, with the engine's strictness: the firmware
# compiles them with -Werror and without exceptions too.
add_library(tandem_firmware_logic STATIC
  ${FW_SRC}/key_translator.cpp
  ${FW_SRC}/sd_paths.cpp
  ${FW_SRC}/sd_storage.cpp
  ${FW_SRC}/status_report.cpp
  ${FW_SRC}/tca8418.cpp
)
target_include_directories(tandem_firmware_logic PUBLIC ${FW_SRC} ${REPO_ROOT}/engine/include)
target_compile_options(tandem_firmware_logic PRIVATE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror -fno-exceptions
)

# doctest's REQUIRE needs exceptions, so the tests themselves keep them.
add_executable(tandem_firmware_host_tests
  test_main.cpp
  test_key_translator.cpp
  test_sd_paths.cpp
  test_sd_storage.cpp
  test_tca8418.cpp
  test_loop_timing.cpp
  test_status_report.cpp
)
target_link_libraries(tandem_firmware_host_tests PRIVATE tandem_firmware_logic)
target_include_directories(tandem_firmware_host_tests SYSTEM PRIVATE ${REPO_ROOT}/third_party/doctest)
target_compile_options(tandem_firmware_host_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME tandem_firmware_host_tests COMMAND tandem_firmware_host_tests)

# Host-side tests of the firmware's own sources: firmware/cardputer/src compiled
# for the host against the real M5GFX 0.3.1 (its SDL panel), thin stand-ins for
# M5Unified/M5Cardputer/Arduino/ESP-IDF (fakes/) and a virtual board (board/).
# See README.md.
#
#   cmake -S firmware/native-experiment -B build-fw-native
#   cmake --build build-fw-native -j
#   build-fw-native/tandem-fw-native --help
#
# The M5 libraries come from the firmware's own PlatformIO install of the
# pinned versions (`pio pkg install -e cardputer --skip-dependencies` in
# firmware/cardputer, README.md "Build"), or from any directory holding M5GFX/
# and M5Cardputer/ at those versions.

cmake_minimum_required(VERSION 3.20)
project(tandem_fw_native LANGUAGES C CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

# The device's compiler (xtensa GCC) makes char unsigned; Apple clang on arm64
# and GCC on x86-64 make it signed. Everything here, the engine and the
# reference included, compiles as the device does. M5Cardputer's key table
# (Keyboard.h) depends on it: its values above 0x7F don't fit a signed char,
# which GCC rejects even in a system header.
add_compile_options(-funsigned-char)

set(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(FW_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../cardputer/src CACHE PATH
    "firmware sources to compile (another checkout's, to test an older firmware)")
set(M5_LIBDEPS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../cardputer/.pio/libdeps/cardputer CACHE PATH
    "directory holding M5GFX/ (0.3.1) and M5Cardputer/ (2d4fa66; its metadata says 1.1.1)")
option(NATIVE_COVERAGE "instrument the firmware sources for llvm-cov" OFF)
set(NATIVE_FIRMWARE_VERSION "0.1.0-native" CACHE STRING "what the firmware's status lines report as fw=")

# The coverage flags below are Clang's source-based coverage (llvm-cov); GCC
# rejects them. Say so at configure time rather than as a compile error.
if(NATIVE_COVERAGE AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "NATIVE_COVERAGE needs Clang (llvm-cov); the C++ compiler is ${CMAKE_CXX_COMPILER_ID}")
endif()

foreach(lib M5GFX M5Cardputer)
  if(NOT EXISTS ${M5_LIBDEPS_DIR}/${lib}/src)
    message(FATAL_ERROR "${lib} not found in ${M5_LIBDEPS_DIR}: run `pio pkg install -e cardputer "
                        "--skip-dependencies` in firmware/cardputer (README.md) or set -DM5_LIBDEPS_DIR")
  endif()
endforeach()

find_package(SDL2 CONFIG REQUIRED)

# The engine and the host helpers (key scripts, PNG), built as the firmware
# builds the engine: without the tests' hook.
set(TANDEM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(${REPO_ROOT}/third_party ${CMAKE_BINARY_DIR}/third_party)
add_subdirectory(${REPO_ROOT}/engine ${CMAKE_BINARY_DIR}/engine)
add_subdirectory(${REPO_ROOT}/platform/host ${CMAKE_BINARY_DIR}/platform_host)
# tandem-headless, the oracle the scenarios and stage C judge against, from this
# tree's engine: one build folder holds every binary the registered tests run.
add_subdirectory(${REPO_ROOT}/platform/headless ${CMAKE_BINARY_DIR}/platform_headless)

# M5GFX 0.3.1, unmodified, on its SDL back end (selected by the SDL headers):
# the source list of its own CMakeLists.txt.
set(M5GFX_DIR ${M5_LIBDEPS_DIR}/M5GFX)
add_library(m5gfx_sdl STATIC
  ${M5GFX_DIR}/src/M5GFX.cpp
  ${M5GFX_DIR}/src/lgfx/v1/lgfx_v1.cpp
  ${M5GFX_DIR}/src/lgfx/v1/lgfx_v1_panel.cpp
  ${M5GFX_DIR}/src/lgfx/v1/lgfx_v1_touch.cpp
  ${M5GFX_DIR}/src/lgfx/v1/lgfx_v1_platforms.cpp
  ${M5GFX_DIR}/src/lgfx/v1/LGFXBase.cpp
  ${M5GFX_DIR}/src/lgfx/v1/lgfx_fonts.cpp
  ${M5GFX_DIR}/src/lgfx/v1/panel/Panel_M5HDMI.cpp
  ${M5GFX_DIR}/src/lgfx/Fonts/efont/lgfx_efont_cn.c
  ${M5GFX_DIR}/src/lgfx/Fonts/efont/lgfx_efont_ja.c
  ${M5GFX_DIR}/src/lgfx/Fonts/efont/lgfx_efont_kr.c
  ${M5GFX_DIR}/src/lgfx/Fonts/efont/lgfx_efont_tw.c
  ${M5GFX_DIR}/src/lgfx/Fonts/IPA/lgfx_font_japan.c
  ${M5GFX_DIR}/src/lgfx/utility/lgfx_miniz.c
  ${M5GFX_DIR}/src/lgfx/utility/lgfx_pngle.c
  ${M5GFX_DIR}/src/lgfx/utility/lgfx_qoi.c
  ${M5GFX_DIR}/src/lgfx/utility/lgfx_qrcode.c
  ${M5GFX_DIR}/src/lgfx/utility/lgfx_tjpgd.c
)
target_include_directories(m5gfx_sdl SYSTEM PUBLIC ${M5GFX_DIR}/src)
target_link_libraries(m5gfx_sdl PUBLIC SDL2::SDL2)
target_compile_features(m5gfx_sdl PUBLIC cxx_std_17)
target_compile_options(m5gfx_sdl PRIVATE -w)

# The virtual board and the fakes. fakes/ comes first on the include path, so
# <M5Cardputer.h>, <M5Unified.h>, <Arduino.h>, <SD.h>... are the stand-ins;
# M5Cardputer's src/ follows only for its key table.
add_library(native_board STATIC
  board/virtual_board.cpp
)
target_include_directories(native_board PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/fakes
  ${CMAKE_CURRENT_SOURCE_DIR}/board
  ${FW_SRC_DIR}
  ${REPO_ROOT}/engine/include
)
target_include_directories(native_board SYSTEM PUBLIC ${M5_LIBDEPS_DIR}/M5Cardputer/src)
target_compile_definitions(native_board PUBLIC BOARD_ID=24
  TANDEM_FIRMWARE_VERSION="${NATIVE_FIRMWARE_VERSION}")
target_link_libraries(native_board PUBLIC m5gfx_sdl ${CMAKE_DL_LIBS})
target_compile_features(native_board PUBLIC cxx_std_20)
target_compile_options(native_board PRIVATE -Wall -Wextra -Werror)

# The firmware's sources, unmodified, with the device build's own warnings
# (platformio.ini build_src_flags) and its C++ standard (the framework's
# gnu++2a; C++20 here). flash_guard.cpp (ESP-IDF link-time wraps) and diag.cpp
# (diagnostics build) are not part of this experiment.
add_library(firmware_native STATIC
  ${FW_SRC_DIR}/main.cpp
  ${FW_SRC_DIR}/keyboard.cpp
  ${FW_SRC_DIR}/screen.cpp
  ${FW_SRC_DIR}/tca8418.cpp
  ${FW_SRC_DIR}/key_translator.cpp
  ${FW_SRC_DIR}/sd_storage.cpp
  ${FW_SRC_DIR}/sd_paths.cpp
  ${FW_SRC_DIR}/status_report.cpp
)
target_link_libraries(firmware_native PUBLIC native_board tandem_engine)
target_compile_features(firmware_native PUBLIC cxx_std_20)
# Clang's -Wall includes -Wunused-const-variable, GCC's (the device compiler)
# doesn't for C++: main.cpp's kDiagSavesRoot is used only in the diagnostics
# build, so clang rejects the game build without this (finding N1, README).
target_compile_options(firmware_native PRIVATE -Wall -Wextra -Wshadow -Werror -fno-exceptions
  -Wno-unused-const-variable)
if(NATIVE_COVERAGE)
  target_compile_options(firmware_native PRIVATE -fprofile-instr-generate -fcoverage-mapping)
endif()

# native_vfs.cpp is linked as an object, never from an archive: its open,
# stat, mkdir... must be the definitions the firmware's calls bind to.
add_executable(tandem-fw-native harness/run.cpp board/native_vfs.cpp)
target_link_libraries(tandem-fw-native PRIVATE firmware_native native_board tandem_host)
# The engine's private draw.hpp/layout.hpp, for the footer check (harness only).
target_include_directories(tandem-fw-native PRIVATE ${REPO_ROOT}/engine/src)
target_compile_options(tandem-fw-native PRIVATE -Wall -Wextra -Werror)
if(NATIVE_COVERAGE)
  target_link_options(tandem-fw-native PRIVATE -fprofile-instr-generate)
endif()

# The test build (env:cardputer-test, docs/research/test-build.md): main.cpp
# compiled inside src/test_hooks/test_main.cpp, the protocol, and the other
# firmware sources, on the virtual board with its serial port bridged to a
# host (harness/bridge.cpp). Only when the firmware tree has the test hooks.
#
# The device links the test build with -Wl,--wrap for loop, drainKeyEvents,
# showMessage and presentFrame; ld64 has no --wrap. Instead each caller's file
# is compiled with the wrapped name redefined, so its calls land in
# harness/test_build_seams.cpp, which forwards them to test_main.cpp's
# __wrap_ functions and defines the __real_ ones; bridge.cpp calls the loop
# wrapper itself. Object libraries, because the renames must reach only these
# copies of the files, not tandem-fw-native's.
if(EXISTS ${FW_SRC_DIR}/test_hooks/test_main.cpp)
  set(FW_TEST_FLAGS -Wall -Wextra -Wshadow -Werror -fno-exceptions -Wno-unused-const-variable)
  function(fw_test_objects name)
    add_library(${name} OBJECT ${ARGN})
    target_link_libraries(${name} PRIVATE native_board tandem_engine)
    target_include_directories(${name} PRIVATE ${FW_SRC_DIR}/test_hooks)
    target_compile_definitions(${name} PRIVATE TANDEM_FW_TEST_HOOKS=1)
    target_compile_features(${name} PRIVATE cxx_std_20)
    target_compile_options(${name} PRIVATE ${FW_TEST_FLAGS})
  endfunction()
  fw_test_objects(fw_test_plain
    ${FW_SRC_DIR}/test_hooks/test_protocol.cpp
    ${FW_SRC_DIR}/screen.cpp
    ${FW_SRC_DIR}/tca8418.cpp
    ${FW_SRC_DIR}/key_translator.cpp
    ${FW_SRC_DIR}/sd_storage.cpp
    ${FW_SRC_DIR}/sd_paths.cpp
    ${FW_SRC_DIR}/status_report.cpp
  )
  # keyboard.cpp's poll calls drainKeyEvents (wrapped on the device).
  fw_test_objects(fw_test_keyboard ${FW_SRC_DIR}/keyboard.cpp)
  target_compile_definitions(fw_test_keyboard PRIVATE drainKeyEvents=native_wrap_drainKeyEvents)
  # main.cpp, inside test_main.cpp, calls showMessage and presentFrame.
  fw_test_objects(fw_test_main ${FW_SRC_DIR}/test_hooks/test_main.cpp)
  # The version names it a test build, as the device's -test suffix does.
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # GCC has no switch for a macro defined twice on the command line: it
    # warns, which -Werror makes an error, and -Wno-macro-redefined is Clang's.
    # Compile options follow all the definitions on the command line, so the
    # board's value is undefined first and then replaced.
    target_compile_definitions(fw_test_main PRIVATE showMessage=native_wrap_showMessage
      presentFrame=native_wrap_presentFrame)
    target_compile_options(fw_test_main PRIVATE -UTANDEM_FIRMWARE_VERSION
      "-DTANDEM_FIRMWARE_VERSION=\"${NATIVE_FIRMWARE_VERSION}-test\"")
  else()
    # It comes after native_board's definition on the command line, so it
    # wins; the warning about the redefinition is expected.
    target_compile_definitions(fw_test_main PRIVATE showMessage=native_wrap_showMessage
      presentFrame=native_wrap_presentFrame TANDEM_FIRMWARE_VERSION="${NATIVE_FIRMWARE_VERSION}-test")
    target_compile_options(fw_test_main PRIVATE -Wno-macro-redefined)
  endif()

  add_executable(tandem-fw-native-test harness/bridge.cpp harness/test_build_seams.cpp board/native_vfs.cpp
    $<TARGET_OBJECTS:fw_test_plain> $<TARGET_OBJECTS:fw_test_keyboard> $<TARGET_OBJECTS:fw_test_main>)
  target_link_libraries(tandem-fw-native-test PRIVATE native_board tandem_engine)
  target_compile_options(tandem-fw-native-test PRIVATE -Wall -Wextra -Werror)
endif()

# The compiled-content candidate (env:cardputer-d2: -D TANDEM_COMPILED_ROLES=1,
# version X.Y.Z-d2): the same firmware sources again, reading every role from
# its compiled package ("<stem>.tpk") instead of its TOML. tandem-fw-native-d2
# is the game build; tandem-fw-native-test-d2 the test build with the same
# define, a build the device doesn't have (the test env reads TOML), made here
# so the test protocol and native stage C can drive the compiled path
# (docs/research/native-d2.md). Every D2 object gets the define and the -d2
# version, as every object of the device's env does.
option(NATIVE_D2 "also build the compiled-content (D2) variants" ON)
set(NATIVE_D2_VERSION "${NATIVE_FIRMWARE_VERSION}-d2")

# The board's TANDEM_FIRMWARE_VERSION, replaced on one target (as fw_test_main
# does above, for each compiler).
function(fw_replace_version target version)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(${target} PRIVATE -UTANDEM_FIRMWARE_VERSION "-DTANDEM_FIRMWARE_VERSION=\"${version}\"")
  else()
    target_compile_definitions(${target} PRIVATE TANDEM_FIRMWARE_VERSION="${version}")
    target_compile_options(${target} PRIVATE -Wno-macro-redefined)
  endif()
endfunction()

if(NATIVE_D2)
  get_target_property(FW_GAME_SOURCES firmware_native SOURCES)
  add_library(firmware_native_d2 STATIC ${FW_GAME_SOURCES})
  target_link_libraries(firmware_native_d2 PUBLIC native_board tandem_engine)
  target_compile_features(firmware_native_d2 PUBLIC cxx_std_20)
  target_compile_options(firmware_native_d2 PRIVATE -Wall -Wextra -Wshadow -Werror -fno-exceptions
    -Wno-unused-const-variable)
  target_compile_definitions(firmware_native_d2 PRIVATE TANDEM_COMPILED_ROLES=1)
  fw_replace_version(firmware_native_d2 "${NATIVE_D2_VERSION}")
  if(NATIVE_COVERAGE)
    target_compile_options(firmware_native_d2 PRIVATE -fprofile-instr-generate -fcoverage-mapping)
  endif()

  add_executable(tandem-fw-native-d2 harness/run.cpp board/native_vfs.cpp)
  target_link_libraries(tandem-fw-native-d2 PRIVATE firmware_native_d2 native_board tandem_host)
  target_include_directories(tandem-fw-native-d2 PRIVATE ${REPO_ROOT}/engine/src)
  target_compile_options(tandem-fw-native-d2 PRIVATE -Wall -Wextra -Werror)
  # run.cpp prints the version it was compiled with; it must be the D2 one.
  fw_replace_version(tandem-fw-native-d2 "${NATIVE_D2_VERSION}")
  if(NATIVE_COVERAGE)
    target_link_options(tandem-fw-native-d2 PRIVATE -fprofile-instr-generate)
  endif()

  if(TARGET fw_test_main)
    set(NATIVE_D2_TEST_VERSION "${NATIVE_D2_VERSION}-test")
    get_target_property(FW_TEST_PLAIN_SOURCES fw_test_plain SOURCES)
    fw_test_objects(fw_test_plain_d2 ${FW_TEST_PLAIN_SOURCES})
    fw_test_objects(fw_test_keyboard_d2 ${FW_SRC_DIR}/keyboard.cpp)
    target_compile_definitions(fw_test_keyboard_d2 PRIVATE drainKeyEvents=native_wrap_drainKeyEvents)
    fw_test_objects(fw_test_main_d2 ${FW_SRC_DIR}/test_hooks/test_main.cpp)
    target_compile_definitions(fw_test_main_d2 PRIVATE showMessage=native_wrap_showMessage
      presentFrame=native_wrap_presentFrame)
    foreach(t fw_test_plain_d2 fw_test_keyboard_d2 fw_test_main_d2)
      target_compile_definitions(${t} PRIVATE TANDEM_COMPILED_ROLES=1)
      fw_replace_version(${t} "${NATIVE_D2_TEST_VERSION}")
    endforeach()
    add_executable(tandem-fw-native-test-d2 harness/bridge.cpp harness/test_build_seams.cpp board/native_vfs.cpp
      $<TARGET_OBJECTS:fw_test_plain_d2> $<TARGET_OBJECTS:fw_test_keyboard_d2> $<TARGET_OBJECTS:fw_test_main_d2>)
    target_link_libraries(tandem-fw-native-test-d2 PRIVATE native_board tandem_engine)
    target_compile_options(tandem-fw-native-test-d2 PRIVATE -Wall -Wextra -Werror)
  endif()
endif()

# The build records (harness/build_record.cmake): every binary the suites run names
# the sources it was built from, and the runners refuse one whose sources have changed
# since. The whole firmware tree, the engine, the host platform and this harness are
# recorded for every binary (and are link dependencies of each), so an edit anywhere
# relinks them all: a few seconds, never a stale binary passing for a new one.
# The firmware binaries' records also name the libraries: platformio.ini, which pins
# them, each one's install metadata (a new version or another install has other
# metadata), and M5Cardputer's sources, whose key table the firmware and the board
# both read (a Git install whose metadata keeps its version across commits). They are
# recorded as installed (INSTALLED_UNDER): no checkout holds them when M5_LIBDEPS_DIR is
# outside the tree, so they don't count in comparing the tree with a checkout.
include(${CMAKE_CURRENT_SOURCE_DIR}/harness/build_record.cmake)
set(library_record_files ${CMAKE_CURRENT_SOURCE_DIR}/../cardputer/platformio.ini)
foreach(lib M5Cardputer M5GFX M5Unified IRremote)
  # CONFIGURE_DEPENDS: a reinstall that adds or drops one of these reconfigures.
  file(GLOB metadata CONFIGURE_DEPENDS ${M5_LIBDEPS_DIR}/${lib}/library.json
       ${M5_LIBDEPS_DIR}/${lib}/library.properties ${M5_LIBDEPS_DIR}/${lib}/.piopm)
  list(APPEND library_record_files ${metadata})
endforeach()
foreach(t tandem-fw-native tandem-fw-native-test tandem-fw-native-d2 tandem-fw-native-test-d2)
  if(TARGET ${t})
    tandem_build_record(${t}
      DIRS ${FW_SRC_DIR} ${REPO_ROOT}/engine/include ${REPO_ROOT}/engine/src ${REPO_ROOT}/platform/host
           ${REPO_ROOT}/third_party ${CMAKE_CURRENT_SOURCE_DIR}/board ${CMAKE_CURRENT_SOURCE_DIR}/fakes
           ${CMAKE_CURRENT_SOURCE_DIR}/harness ${M5_LIBDEPS_DIR}/M5Cardputer/src
      FILES ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt ${REPO_ROOT}/engine/CMakeLists.txt ${library_record_files}
      INSTALLED_UNDER ${M5_LIBDEPS_DIR})
  endif()
endforeach()

# tandem-headless, when this tree builds it, gets a build record too, checked by every runner
# that takes --headless. It makes the scenario references and the twin's frames, and it
# compiles the D2 and full-size cards: one linked before a change to the package compiler
# (platform/host) stages cards the tree's own compiler can't make, and the suites pass on them.
# The record covers what it is built from: the engine, platform/host, platform/headless and
# third_party, and the CMake files that configure them.
if(TARGET tandem-headless)
  tandem_build_record(tandem-headless
    DIRS ${REPO_ROOT}/engine/include ${REPO_ROOT}/engine/src ${REPO_ROOT}/platform/host
         ${REPO_ROOT}/platform/headless ${REPO_ROOT}/third_party
    FILES ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt ${REPO_ROOT}/engine/CMakeLists.txt ${TANDEM_BUILD_RECORD_SCRIPT})
endif()

# Tests: `ctest --test-dir build-fw-native` runs the default native checks, each judged
# by its suite's own oracle. What is registered, and the on-demand checks that are not
# on purpose: README.md, "Tests and CI". Python 3.9 or newer, as the suites' scripts need.
enable_testing()
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(NATIVE_TEST_OUT ${CMAKE_BINARY_DIR}/test-out)

# native_suite(<name> <command>...): runs <command> --out <a new folder>. Each suite
# refuses a folder that isn't empty, so the test removes its own folder first.
function(native_suite name)
  add_test(NAME ${name} COMMAND sh -c "rm -rf -- \"$0\" && exec \"$@\" --out \"$0\""
                                ${NATIVE_TEST_OUT}/${name} ${ARGN})
  set_tests_properties(${name} PROPERTIES TIMEOUT 600)
endfunction()

# native_unit_tests(<name> <folder>): the unittest suite in <folder>. unittest exits 0
# with skipped tests or expected failures ("OK (skipped=7)"); here either fails the
# test, as Tandem's CI gate (junit_gate.py) fails a skipped CTest test.
function(native_unit_tests name folder)
  set(dir ${CMAKE_CURRENT_SOURCE_DIR}/${folder})
  add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE} -I -B -m unittest discover -s ${dir} -t ${dir})
  set_tests_properties(${name} PROPERTIES TIMEOUT 600 FAIL_REGULAR_EXPRESSION "\nOK \\("
    ENVIRONMENT "TANDEM_FW_NATIVE=$<TARGET_FILE:tandem-fw-native>;TANDEM_HEADLESS=$<TARGET_FILE:tandem-headless>")
endfunction()

native_suite(native_scenarios ${CMAKE_CURRENT_SOURCE_DIR}/run-experiment.sh
  --native $<TARGET_FILE:tandem-fw-native> --headless $<TARGET_FILE:tandem-headless>)
native_unit_tests(native_harness_unit_tests tests)
native_unit_tests(native_stage_c_unit_tests stage-c/tests)

# Stage C on both content backends, against the test build (README.md, "Tests and
# CI"). Serial: its fault cases time real waits. Only an older firmware tree
# (FW_SRC_DIR) has no test build to drive; with one, a missing oracle is an error,
# not two tests gone from ctest without a word.
if(TARGET tandem-fw-native-test)
  if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/stage-c/oracle/CMakeLists.txt)
    message(FATAL_ERROR "stage-c/oracle/CMakeLists.txt is missing, so stage C can't be registered "
                        "(README.md, \"Tests and CI\")")
  endif()
  add_subdirectory(stage-c/oracle ${CMAKE_BINARY_DIR}/stage-c-oracle)
  set(STAGE_C ${Python3_EXECUTABLE} -I -B ${CMAKE_CURRENT_SOURCE_DIR}/stage-c/stagec.py run
    --headless $<TARGET_FILE:tandem-headless> --oracle $<TARGET_FILE:tandem-stagec-oracle>
    --content ${REPO_ROOT}/content)
  native_suite(native_stage_c_toml ${STAGE_C} --native $<TARGET_FILE:tandem-fw-native-test>)
  set_tests_properties(native_stage_c_toml PROPERTIES RUN_SERIAL TRUE)
  if(NATIVE_D2)
    native_suite(native_stage_c_d2 ${STAGE_C} --backend d2 --native $<TARGET_FILE:tandem-fw-native-test-d2>
      --control-native $<TARGET_FILE:tandem-fw-native-test>)
    set_tests_properties(native_stage_c_d2 PROPERTIES RUN_SERIAL TRUE)
  endif()
endif()

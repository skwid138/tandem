# tandem-stagec-oracle: the native stage C suite's host reference for screen
# text (screen_oracle.cpp). The engine and platform/host only, built as
# tandem-headless builds them; no firmware, no M5 libraries.
#
#   cmake -S firmware/native-experiment/stage-c/oracle -B build-stagec-oracle
#   cmake --build build-stagec-oracle -j 8

cmake_minimum_required(VERSION 3.20)
project(tandem_stagec_oracle LANGUAGES C CXX)

set(CMAKE_CXX_EXTENSIONS OFF)
# The device's compiler (Xtensa GCC) makes char unsigned, and the native harness builds
# everything with -funsigned-char to match. Set here too, so that this oracle built on its own
# (build-stagec-oracle/) compiles the engine as the harness's copy of it does.
add_compile_options(-funsigned-char)
set(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../..)
set(TANDEM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
# Added from the native harness's CMakeLists.txt, which has these already.
if(NOT TARGET tandem_host)
  add_subdirectory(${REPO_ROOT}/third_party ${CMAKE_BINARY_DIR}/third_party)
  add_subdirectory(${REPO_ROOT}/engine ${CMAKE_BINARY_DIR}/engine)
  add_subdirectory(${REPO_ROOT}/platform/host ${CMAKE_BINARY_DIR}/platform_host)
endif()

add_executable(tandem-stagec-oracle screen_oracle.cpp)
target_link_libraries(tandem-stagec-oracle PRIVATE tandem_host)
target_compile_features(tandem-stagec-oracle PRIVATE cxx_std_20)
target_compile_options(tandem-stagec-oracle PRIVATE -Wall -Wextra -Werror)

# Its build record (../../harness/build_record.cmake), checked by every runner that takes --oracle.
# Built as part of another project (the native harness), it also takes that project's compile
# options, so that project's CMakeLists.txt is recorded too.
include(${CMAKE_CURRENT_SOURCE_DIR}/../../harness/build_record.cmake)
set(oracle_record_files ${REPO_ROOT}/engine/CMakeLists.txt ${TANDEM_BUILD_RECORD_SCRIPT})
if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  list(APPEND oracle_record_files ${CMAKE_SOURCE_DIR}/CMakeLists.txt)
endif()
tandem_build_record(tandem-stagec-oracle
  DIRS ${CMAKE_CURRENT_SOURCE_DIR} ${REPO_ROOT}/engine/include ${REPO_ROOT}/engine/src ${REPO_ROOT}/platform/host
       ${REPO_ROOT}/third_party
  FILES ${oracle_record_files})

cmake_minimum_required(VERSION 3.20)
project(tandem LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(TANDEM_BUILD_TESTS "Build the engine and host tests" ON)
option(TANDEM_BUILD_SIMULATOR "Build the SDL2 desktop simulator (needs SDL2)" ON)

if(TANDEM_BUILD_TESTS)
  enable_testing()
endif()

# Structural validation of the reference adventures (tools/validate, Python via
# uv): content/example, and content/lighthouse, whose answers the players
# derive together (derived_from). Skipped with a notice when uv isn't installed.
if(TANDEM_BUILD_TESTS)
  find_program(TANDEM_UV uv)
  if(TANDEM_UV)
    add_test(NAME validate_example_content
      COMMAND ${TANDEM_UV} run --frozen --project ${CMAKE_CURRENT_SOURCE_DIR}/tools/validate
              tandem-validate ${CMAKE_CURRENT_SOURCE_DIR}/content/example)
    add_test(NAME validate_lighthouse_content
      COMMAND ${TANDEM_UV} run --frozen --project ${CMAKE_CURRENT_SOURCE_DIR}/tools/validate
              tandem-validate ${CMAKE_CURRENT_SOURCE_DIR}/content/lighthouse)
  else()
    message(STATUS "uv not found: the content validation test is not registered")
  endif()
endif()

add_subdirectory(third_party)
add_subdirectory(engine)
add_subdirectory(platform/host)

# The headless runner and the simulator arrive on their own branches; build
# them once their directories exist.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/platform/headless/CMakeLists.txt)
  add_subdirectory(platform/headless)
endif()

# content/lighthouse's walkthrough, for both roles, through the real engine,
# like the example's (platform/headless/CMakeLists.txt). Both roles must pass:
# a role without a walkthrough section would only be skipped.
if(TANDEM_BUILD_TESTS AND TARGET tandem-headless)
  add_test(NAME tandem_headless_walkthrough_lighthouse
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-headless>
            "-DARGS=walkthrough|--content|${CMAKE_CURRENT_SOURCE_DIR}/content|--adventure|lighthouse"
            -DEXPECT_EXIT=0 "-DSTDERR_MATCHES=keeper: passed.*pilot: passed"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/platform/headless/tests/expect_exit.cmake)
  set_tests_properties(tandem_headless_walkthrough_lighthouse PROPERTIES LABELS "walkthrough")
endif()
if(TANDEM_BUILD_SIMULATOR AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/platform/desktop/CMakeLists.txt)
  add_subdirectory(platform/desktop)
endif()

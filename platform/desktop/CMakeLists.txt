# tandem-sim: the SDL2 desktop simulator. See README.md.

find_package(SDL2 CONFIG)
if(NOT SDL2_FOUND)
  message(FATAL_ERROR
    "tandem-sim needs SDL2 (macOS: Homebrew sdl2-compat or sdl2; Debian/Ubuntu: libsdl2-dev). "
    "Configure with -DTANDEM_BUILD_SIMULATOR=OFF to build without the simulator.")
endif()

set(TANDEM_PLATFORM_WARNINGS -Wall -Wextra -Wpedantic -Werror)

add_library(tandem_sim_lib STATIC
  key_mapping.cpp
  sim_options.cpp
  view_layout.cpp
)
target_include_directories(tandem_sim_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(tandem_sim_lib PUBLIC tandem_host SDL2::SDL2)
target_compile_options(tandem_sim_lib PRIVATE ${TANDEM_PLATFORM_WARNINGS})

if(TANDEM_BUILD_TESTS)
  # Pure logic: options, key mapping, layout. No video needed.
  add_executable(tandem_sim_tests
    tests/test_main.cpp
    tests/test_key_mapping.cpp
    tests/test_sim_options.cpp
    tests/test_view_layout.cpp
  )
  target_link_libraries(tandem_sim_tests PRIVATE tandem_sim_lib doctest)
  target_compile_options(tandem_sim_tests PRIVATE ${TANDEM_PLATFORM_WARNINGS})
  add_test(NAME tandem_sim_tests COMMAND tandem_sim_tests)
endif()

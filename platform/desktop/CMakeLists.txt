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
  present_pacer.cpp
  sim_options.cpp
  simulator.cpp
  sound_output.cpp
  view_layout.cpp
)
target_include_directories(tandem_sim_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(tandem_sim_lib PUBLIC tandem_host tandem_package_tools SDL2::SDL2)
target_compile_options(tandem_sim_lib PRIVATE ${TANDEM_PLATFORM_WARNINGS})

add_executable(tandem-sim main.cpp)
target_link_libraries(tandem-sim PRIVATE tandem_sim_lib)
target_compile_options(tandem-sim PRIVATE ${TANDEM_PLATFORM_WARNINGS})

if(TANDEM_BUILD_TESTS)
  # Pure logic: options, key mapping, present pacing, layout. No video needed.
  add_executable(tandem_sim_tests
    tests/test_main.cpp
    tests/test_key_mapping.cpp
    tests/test_present_pacer.cpp
    tests/test_sim_options.cpp
    tests/test_view_layout.cpp
    tests/test_sound_output.cpp
  )
  target_link_libraries(tandem_sim_tests PRIVATE tandem_sim_lib doctest)
  target_compile_options(tandem_sim_tests PRIVATE ${TANDEM_PLATFORM_WARNINGS})
  add_test(NAME tandem_sim_tests COMMAND tandem_sim_tests)

  # The Simulator itself, under SDL's dummy video driver.
  add_executable(tandem_sim_sdl_tests
    tests/test_main.cpp
    tests/test_simulator.cpp
    tests/test_simulator_sound.cpp
  )
  target_link_libraries(tandem_sim_sdl_tests PRIVATE tandem_sim_lib doctest)
  target_compile_options(tandem_sim_sdl_tests PRIVATE ${TANDEM_PLATFORM_WARNINGS})
  target_compile_definitions(tandem_sim_sdl_tests PRIVATE TANDEM_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
  add_test(NAME tandem_sim_sdl_tests COMMAND tandem_sim_sdl_tests)
  set_tests_properties(tandem_sim_sdl_tests PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

  # The real executable: smoke runs that exit after a few frames, and its
  # exit codes. The checker script is shared with the headless runner.
  set(expect ${PROJECT_SOURCE_DIR}/platform/headless/tests/expect_exit.cmake)
  set(smoke_dirs "--content|${PROJECT_SOURCE_DIR}/content|--saves|${CMAKE_CURRENT_BINARY_DIR}/smoke/saves|--screenshots-dir|${CMAKE_CURRENT_BINARY_DIR}/smoke/out")
  add_test(NAME tandem_sim_smoke_two_views
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-sim> "-DARGS=${smoke_dirs}|--frames|10"
            -DEXPECT_EXIT=0 -P ${expect})
  add_test(NAME tandem_sim_smoke_one_role
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-sim>
            "-DARGS=${smoke_dirs}|--role|archivist|--scale|1|--frames|5"
            -DEXPECT_EXIT=0 -P ${expect})
  add_test(NAME tandem_sim_smoke_sound
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-sim> "-DARGS=${smoke_dirs}|--sound|--frames|10"
            -DEXPECT_EXIT=0 -DSTDERR_MATCHES=sound -P ${expect})
  set_tests_properties(tandem_sim_smoke_two_views tandem_sim_smoke_one_role tandem_sim_smoke_sound
    PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
  add_test(NAME tandem_sim_cli_help
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-sim> -DARGS=--help
            -DEXPECT_EXIT=0 -DSTDOUT_MATCHES=Usage: -P ${expect})
  add_test(NAME tandem_sim_cli_usage_error
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-sim> "-DARGS=--scale|0"
            -DEXPECT_EXIT=2 -DSTDERR_MATCHES=--scale -P ${expect})
endif()

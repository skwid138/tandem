# tandem-headless: plays walkthroughs and key scripts without a window, for
# tests and CI. See README.md.

set(TANDEM_PLATFORM_WARNINGS -Wall -Wextra -Wpedantic -Werror)

add_library(tandem_headless_lib STATIC
  cue_audition.cpp
  cue_report.cpp
  headless_cli.cpp
  json.cpp
)
target_include_directories(tandem_headless_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# No toml++ here: the engine compiles its own configuration of it, and the
# runner asks the engine for role ids (tandem::adventureRoleIds) instead of
# parsing content itself. The package tools (compile, --compiled) use the
# engine's own loader too.
target_link_libraries(tandem_headless_lib PUBLIC tandem_host tandem_package_tools)
target_compile_options(tandem_headless_lib PRIVATE ${TANDEM_PLATFORM_WARNINGS})

add_executable(tandem-headless main.cpp)
target_link_libraries(tandem-headless PRIVATE tandem_headless_lib)
target_compile_options(tandem-headless PRIVATE ${TANDEM_PLATFORM_WARNINGS})

# tandem-cues: the engine's cue sounds as WAV files, for listening.
add_executable(tandem-cues cues_main.cpp)
target_link_libraries(tandem-cues PRIVATE tandem_headless_lib)
target_compile_options(tandem-cues PRIVATE ${TANDEM_PLATFORM_WARNINGS})

if(TANDEM_BUILD_TESTS)
  add_executable(tandem_headless_tests
    tests/test_main.cpp
    tests/test_cli.cpp
    tests/test_json.cpp
    tests/test_cli_cues.cpp
    tests/test_cue_audition.cpp
  )
  target_link_libraries(tandem_headless_tests PRIVATE tandem_headless_lib doctest)
  target_compile_options(tandem_headless_tests PRIVATE ${TANDEM_PLATFORM_WARNINGS})
  target_compile_definitions(tandem_headless_tests PRIVATE TANDEM_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
  add_test(NAME tandem_headless_tests COMMAND tandem_headless_tests)

  # The real executable, end to end: exact exit codes and stream routing.
  set(expect ${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_exit.cmake)
  add_test(NAME tandem_cues_cli_help
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-cues> -DARGS=--help
            -DEXPECT_EXIT=0 -DSTDOUT_MATCHES=Usage: -P ${expect})
  add_test(NAME tandem_cues_writes_files
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-cues>
            "-DARGS=--out-dir|${CMAKE_CURRENT_BINARY_DIR}/cues"
            -DEXPECT_EXIT=0 "-DSTDOUT_MATCHES=\"cue\": \"problem\"" -P ${expect})
  add_test(NAME tandem_headless_cli_help
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-headless> -DARGS=--help
            -DEXPECT_EXIT=0 -DSTDOUT_MATCHES=Usage: -P ${expect})
  add_test(NAME tandem_headless_cli_no_arguments
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-headless>
            -DEXPECT_EXIT=2 -DSTDERR_MATCHES=usage -P ${expect})
  add_test(NAME tandem_headless_cli_unknown_option
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-headless>
            "-DARGS=walkthrough|--content|${PROJECT_SOURCE_DIR}/content|--adventure|example|--bogus"
            -DEXPECT_EXIT=2 -DSTDERR_MATCHES=--bogus -P ${expect})
  add_test(NAME tandem_headless_cli_missing_content
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-headless>
            "-DARGS=walkthrough|--content|${CMAKE_CURRENT_BINARY_DIR}/no-such-content|--adventure|example"
            -DEXPECT_EXIT=5 "-DSTDOUT_MATCHES=\"version\": 1" -P ${expect})

  # The reference adventure's walkthrough, for both roles, through the real
  # engine.
  add_test(NAME tandem_headless_walkthrough_example
    COMMAND ${CMAKE_COMMAND} -DCOMMAND=$<TARGET_FILE:tandem-headless>
            "-DARGS=walkthrough|--content|${PROJECT_SOURCE_DIR}/content|--adventure|example"
            -DEXPECT_EXIT=0 "-DSTDOUT_MATCHES=archivist.*gardener" -P ${expect})
  set_tests_properties(tandem_headless_walkthrough_example PROPERTIES LABELS "walkthrough")
endif()

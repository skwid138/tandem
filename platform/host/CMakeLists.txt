# Host (desktop) implementations of the engine's platform interfaces, shared
# by the headless runner, the simulator and the tests.

add_library(tandem_host
  host_storage.cpp
  key_script.cpp
  png_writer.cpp
  terminal_text.cpp
  wav_writer.cpp
)
target_include_directories(tandem_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(tandem_host PUBLIC tandem_engine)
target_compile_options(tandem_host PRIVATE -Wall -Wextra -Wpedantic -Werror)

if(TANDEM_BUILD_TESTS)
  add_executable(tandem_host_tests
    tests/test_main.cpp
    tests/test_host_storage.cpp
    tests/test_key_script.cpp
    tests/test_png_writer.cpp
    tests/test_terminal_text.cpp
    tests/test_wav_writer.cpp
  )
  target_link_libraries(tandem_host_tests PRIVATE tandem_host doctest)
  target_compile_options(tandem_host_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME tandem_host_tests COMMAND tandem_host_tests)
endif()

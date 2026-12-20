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

# The host compiler of role packages (the engine's own loader plus a
# serializer and the device reader's checks), the compile-on-read storage
# the simulator, the headless runner and the tests use to play a role from
# its package made fresh from the TOML, the TOML-against-package walkthrough
# comparison, and the SHA-256 the compiler's provenance records. Host only: the firmware
# reads packages and never links this. It uses the engine's internal
# headers (the content model, the loader, the package reader).
add_library(tandem_package_tools
  package_writer.cpp
  compiling_storage.cpp
  sha256.cpp
  source_comparison.cpp
)
target_include_directories(tandem_package_tools PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../../engine/src)
target_link_libraries(tandem_package_tools PUBLIC tandem_engine)
target_compile_options(tandem_package_tools PRIVATE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror -fno-exceptions)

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

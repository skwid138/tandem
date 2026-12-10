add_library(tandem_engine
  src/framebuffer.cpp
  src/game.cpp
)
target_include_directories(tandem_engine PUBLIC include)
target_link_libraries(tandem_engine PUBLIC tomlplusplus)
target_compile_features(tandem_engine PUBLIC cxx_std_17)
# The engine must build for the ESP32 too: no exceptions, strict warnings.
target_compile_options(tandem_engine PRIVATE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror
  -fno-exceptions
)

if(TANDEM_BUILD_TESTS)
  add_executable(tandem_engine_tests
    tests/test_main.cpp
    tests/test_framebuffer.cpp
  )
  target_link_libraries(tandem_engine_tests PRIVATE tandem_engine doctest)
  add_test(NAME tandem_engine_tests COMMAND tandem_engine_tests)
endif()

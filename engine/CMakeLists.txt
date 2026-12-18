set(TANDEM_ENGINE_SOURCES
  src/framebuffer.cpp
  src/game.cpp
  src/text.cpp
  src/loader.cpp
  src/toml_impl.cpp
  src/rules.cpp
  src/role_source.cpp
  src/package.cpp
  src/walkthrough.cpp
  src/font_6x10.cpp
  src/save.cpp
  src/layout.cpp
  src/draw.cpp
  src/keys.cpp
  src/cues.cpp
  src/sound.cpp
  src/library.cpp
)
# The engine must build for the ESP32 too: no exceptions, strict warnings.
set(TANDEM_ENGINE_FLAGS
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror
  -fno-exceptions
)

add_library(tandem_engine ${TANDEM_ENGINE_SOURCES})
target_include_directories(tandem_engine PUBLIC include PRIVATE src)
# toml++ is an implementation detail: no public header includes it, and the
# engine compiles it in its own configuration (src/toml_config.hpp). Linking it
# privately keeps a consumer from mixing that with a header-only build.
target_link_libraries(tandem_engine PRIVATE tomlplusplus)
target_compile_features(tandem_engine PUBLIC cxx_std_17)
target_compile_options(tandem_engine PRIVATE ${TANDEM_ENGINE_FLAGS})
# The engine's tests stand failing role sources in through a hook
# (role_source.hpp). It is compiled only into a build with the tests, so the
# firmware (engine/library.json) and a desktop build without tests have no
# process-wide hook and no indirect call where a role opens.
if(TANDEM_BUILD_TESTS)
  target_compile_definitions(tandem_engine PRIVATE TANDEM_TEST_HOOKS=1)
endif()

# The firmware builds the engine as the Arduino framework's C++20 (forcing
# gnu++17 there drags Matter, Bluetooth and Wi-Fi into the link through
# precompiled std::string code), while the desktop builds C++17. Compiling the
# same sources once more as C++20, with the same flags, makes every desktop
# build catch code that only breaks under C++20. Nothing links these objects.
add_library(tandem_engine_cxx20_check OBJECT ${TANDEM_ENGINE_SOURCES})
target_include_directories(tandem_engine_cxx20_check PRIVATE include src)
target_link_libraries(tandem_engine_cxx20_check PRIVATE tomlplusplus)
set_target_properties(tandem_engine_cxx20_check PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
)
# The device's libstdc++ reaches <iomanip> (std::quoted, std::put_time...) through
# toml.hpp's <chrono> in C++20 mode; Apple's libc++ doesn't. Forcing those
# headers in makes an unqualified call that ADL would resolve to a std::
# function fail here first, as it would on the device. Like the firmware, it is
# compiled without the tests' hook (TANDEM_TEST_HOOKS), so every desktop build
# compiles both forms.
target_compile_options(tandem_engine_cxx20_check PRIVATE ${TANDEM_ENGINE_FLAGS}
  "SHELL:-include iomanip" "SHELL:-include chrono" "SHELL:-include sstream")

if(TANDEM_BUILD_TESTS)
  add_executable(tandem_engine_tests
    tests/test_main.cpp
    tests/test_framebuffer.cpp
    tests/test_text.cpp
    tests/test_loader.cpp
    tests/test_rules.cpp
    tests/test_walkthrough.cpp
    tests/test_save.cpp
    tests/test_save_protection.cpp
    tests/test_save_model.cpp
    tests/test_layout.cpp
    tests/test_game.cpp
    tests/test_persistence.cpp
    tests/test_allocation.cpp
    tests/test_toml_hardening.cpp
    tests/test_recovery.cpp
    tests/test_cues.cpp
    tests/test_sound.cpp
    tests/test_library.cpp
    tests/test_content_seam.cpp
    tests/test_packages.cpp
  )
  # The tests exercise the facade and, for the pure modules (text rules,
  # layout, save records), their internal headers in src/.
  target_include_directories(tandem_engine_tests PRIVATE src)
  # HostStorage reads the reference adventure in content/example from disk;
  # tandem_host links the engine itself.
  target_link_libraries(tandem_engine_tests PRIVATE tandem_host tandem_package_tools doctest)
  target_compile_definitions(tandem_engine_tests PRIVATE
    TANDEM_CONTENT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../content"
    TANDEM_ENGINE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
    TANDEM_TEST_HOOKS=1
  )
  target_compile_options(tandem_engine_tests PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror
  )
  add_test(NAME tandem_engine_tests COMMAND tandem_engine_tests)
  # The same suite with every role read from its compiled package.
  add_test(NAME tandem_engine_tests_packages COMMAND tandem_engine_tests)
  set_tests_properties(tandem_engine_tests_packages PROPERTIES ENVIRONMENT "TANDEM_ROLE_SOURCE=package")

  # Seeded fuzz smoke test over mutated copies of content/example: must not
  # crash. Run the binary by hand with more iterations for a deeper search.
  add_executable(tandem_engine_fuzz tests/fuzz_smoke.cpp)
  target_include_directories(tandem_engine_fuzz PRIVATE src)
  target_link_libraries(tandem_engine_fuzz PRIVATE tandem_host tandem_package_tools)
  target_compile_definitions(tandem_engine_fuzz PRIVATE
    TANDEM_CONTENT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../content"
  )
  target_compile_options(tandem_engine_fuzz PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror
  )
  add_test(NAME tandem_engine_fuzz_smoke COMMAND tandem_engine_fuzz 3000 20261210)

  # The committed glyph table must match what the generator makes from the
  # vendored BDF (engine/font/PROVENANCE.md).
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME tandem_font_table_up_to_date
      COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/font/generate_font.py --check)
  else()
    message(STATUS "Python 3 not found: the font table check is not registered")
  endif()
endif()

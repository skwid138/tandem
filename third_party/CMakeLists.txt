# Vendored single-header libraries, pinned; see PROVENANCE.md.

add_library(tomlplusplus INTERFACE)
# SYSTEM keeps the engine's strict warnings off third-party code.
target_include_directories(tomlplusplus SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/tomlplusplus)
# The engine is built without exceptions (it must also run on the ESP32), so
# toml++ reports parse errors through toml::parse_result instead.
target_compile_definitions(tomlplusplus INTERFACE TOML_EXCEPTIONS=0)

add_library(doctest INTERFACE)
target_include_directories(doctest SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/doctest)

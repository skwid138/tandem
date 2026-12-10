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

add_subdirectory(third_party)
add_subdirectory(engine)
add_subdirectory(platform/host)

# The headless runner and the simulator arrive on their own branches; build
# them once their directories exist.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/platform/headless/CMakeLists.txt)
  add_subdirectory(platform/headless)
endif()
if(TANDEM_BUILD_SIMULATOR AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/platform/desktop/CMakeLists.txt)
  add_subdirectory(platform/desktop)
endif()

cmake_minimum_required(VERSION 3.16)
project(CacheSim VERSION 1.0 DESCRIPTION "FIFO vs LRU cache simulator" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()

option(CACHESIM_BUILD_GUI "Build the Allegro 5 GUI (cachesim_gui)" ON)

function(cachesim_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

# Core library: no graphics code, so the command-line runner and the tests build without Allegro.
add_library(cachesim_core STATIC
  src/core/Cache.cpp src/core/Options.cpp src/core/Trace.cpp src/core/Types.cpp)
target_include_directories(cachesim_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
cachesim_warnings(cachesim_core)

add_executable(cachesim_cli src/cli/main.cpp)
target_link_libraries(cachesim_cli PRIVATE cachesim_core)
cachesim_warnings(cachesim_cli)

enable_testing()
add_executable(cachesim_tests tests/test_cache.cpp tests/test_trace.cpp tests/test_simulator.cpp)
target_link_libraries(cachesim_tests PRIVATE cachesim_core)
target_compile_definitions(cachesim_tests PRIVATE CACHESIM_TRACE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/traces")
cachesim_warnings(cachesim_tests)
add_test(NAME cachesim_tests COMMAND cachesim_tests)

# GUI: needs Allegro 5 with the font, TTF and primitives addons.
if(CACHESIM_BUILD_GUI)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(ALLEGRO QUIET IMPORTED_TARGET allegro-5 allegro_main-5 allegro_font-5
                      allegro_ttf-5 allegro_primitives-5)
  endif()
  if(ALLEGRO_FOUND)
    add_executable(cachesim_gui src/gui/main.cpp src/gui/Renderer.cpp)
    target_link_libraries(cachesim_gui PRIVATE cachesim_core PkgConfig::ALLEGRO)
    target_compile_definitions(cachesim_gui PRIVATE CACHESIM_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
    cachesim_warnings(cachesim_gui)
  else()
    message(WARNING "Allegro 5 or pkg-config was not found, so cachesim_gui will not be built. "
                    "cachesim_cli and cachesim_tests do not need them.")
  endif()
endif()

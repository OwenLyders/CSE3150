cmake_minimum_required(VERSION 3.16)
project(CacheSim DESCRIPTION "FIFO vs LRU cache simulator" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Core library: no graphics code, so the command-line runner and the tests build without Allegro.
add_library(cachesim_core STATIC src/core/Cache.cpp src/core/Trace.cpp)
target_include_directories(cachesim_core PUBLIC src)

add_executable(cachesim_cli src/cli/main.cpp)
target_link_libraries(cachesim_cli PRIVATE cachesim_core)

enable_testing()
add_executable(cachesim_tests tests/tests.cpp)
target_link_libraries(cachesim_tests PRIVATE cachesim_core)
target_compile_definitions(cachesim_tests PRIVATE CACHESIM_TRACE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/traces")
add_test(NAME cachesim_tests COMMAND cachesim_tests)

# GUI: needs pkg-config and Allegro 5 with the font, TTF and primitives addons.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(ALLEGRO QUIET IMPORTED_TARGET allegro-5 allegro_main-5 allegro_font-5
                    allegro_ttf-5 allegro_primitives-5)
endif()
if(ALLEGRO_FOUND)
  add_executable(cachesim_gui src/gui/main.cpp)
  target_link_libraries(cachesim_gui PRIVATE cachesim_core PkgConfig::ALLEGRO)
  target_compile_definitions(cachesim_gui PRIVATE CACHESIM_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
else()
  message(WARNING "Allegro 5 or pkg-config was not found, so cachesim_gui will not be built.")
endif()

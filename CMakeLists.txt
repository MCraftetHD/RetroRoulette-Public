cmake_minimum_required(VERSION 3.21)
project(RetroRoulette VERSION 0.13.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets Network Multimedia)

set(NESRECOMP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nesrecomp")
if(NOT EXISTS "${NESRECOMP_SOURCE_DIR}/runner/cyc/project/CMakeLists.txt")
  message(FATAL_ERROR "NESRecomp source is missing. Clone with --recurse-submodules or run: git submodule update --init --recursive")
endif()

add_executable(retro-roulette
  src/main.cpp
  src/roulette_core.cpp
  src/roulette_core.hpp
  src/rom_catalog.cpp
  src/rom_catalog.hpp
  src/rom_patch.cpp
  src/rom_patch.hpp
  src/runner_audio_patch.cpp
  src/runner_audio_patch.hpp
  src/shared_seed.cpp
  src/shared_seed.hpp
)
target_link_libraries(retro-roulette PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Multimedia)
target_compile_definitions(retro-roulette PRIVATE
  RR_VERSION="${PROJECT_VERSION}"
  RR_NESRECOMP_SOURCE_DIR="${NESRECOMP_SOURCE_DIR}"
  RR_SUPPORT_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

if(MSVC)
  target_compile_options(retro-roulette PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(retro-roulette PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(roulette-core-test tests/core_test.cpp src/roulette_core.cpp src/roulette_core.hpp src/rom_catalog.cpp src/rom_catalog.hpp src/rom_patch.cpp src/rom_patch.hpp src/runner_audio_patch.cpp src/runner_audio_patch.hpp src/shared_seed.cpp src/shared_seed.hpp)
  target_include_directories(roulette-core-test PRIVATE src)
  target_compile_definitions(roulette-core-test PRIVATE RR_SUPPORT_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME roulette-core COMMAND roulette-core-test)
endif()

install(TARGETS retro-roulette RUNTIME DESTINATION bin)
install(FILES cmake/retro_roulette_runner_audio.cmake DESTINATION share/retro-roulette/cmake)
install(PROGRAMS scripts/diagnose-game.py DESTINATION share/retro-roulette/scripts)
# Ship the upstream source/toolchain code, not any cartridge images. The native
# launcher needs this source tree when a player asks to build a game from their
# own ROM. Preserve upstream licenses and source notices.
install(DIRECTORY "${NESRECOMP_SOURCE_DIR}/" DESTINATION share/retro-roulette/nesrecomp
  PATTERN ".git" EXCLUDE
  PATTERN ".github" EXCLUDE
  PATTERN "docs" EXCLUDE
  PATTERN "tests" EXCLUDE
)

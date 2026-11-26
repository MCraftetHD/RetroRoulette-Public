cmake_minimum_required(VERSION 3.21)
project(RetroRoulette VERSION 0.18.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets Network Multimedia WebSockets)

set(NESRECOMP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nesrecomp")
set(SNESRECOMP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/snesrecomp")
# Keep in sync with the checked-in NESRecomp/SNESRecomp submodule gitlinks.
# Used for app-data cache keys and bootstrapping submodules in source ZIPs.
set(RR_NESRECOMP_REF "4f11ad150189d78709a3da2893e19a0045edcd6c")
set(RR_SNESRECOMP_REF "80a41241e39bfffd384506fbe7ca65b386e03050")
# The SNES build helper patches the pinned framework at build time. Its patch
# revision is part of every SNES build flavour, so a new patch retires existing
# native builds (the library shows BUILD NATIVE again) instead of launching a
# binary that predates the fix. Read it from the helper so the two cannot drift.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_snes.py" RR_SNES_PATCH_LINES
     REGEX [[^_FRAMEWORK_PATCH_REVISION *= *"[^"]+"]])
list(LENGTH RR_SNES_PATCH_LINES RR_SNES_PATCH_COUNT)
if(NOT RR_SNES_PATCH_COUNT EQUAL 1)
  message(FATAL_ERROR "Could not read _FRAMEWORK_PATCH_REVISION from scripts/build_snes.py")
endif()
string(REGEX REPLACE [[.*"([^"]+)".*]] [[\1]] RR_SNES_PATCH_REVISION "${RR_SNES_PATCH_LINES}")
message(STATUS "SNES runtime compatibility patch: ${RR_SNES_PATCH_REVISION}")
if(NOT EXISTS "${SNESRECOMP_SOURCE_DIR}/runner/runner.cmake")
  message(FATAL_ERROR "SNESRecomp source is required. Clone with --recurse-submodules or run: git submodule update --init --recursive")
endif()
set(RR_HAVE_SNESRECOMP ON)
if(NOT EXISTS "${NESRECOMP_SOURCE_DIR}/runner/cyc/project/CMakeLists.txt" OR
   NOT EXISTS "${NESRECOMP_SOURCE_DIR}/lib/recomp-net/CMakeLists.txt" OR
   NOT EXISTS "${NESRECOMP_SOURCE_DIR}/lib/retcomm-rbengine/CMakeLists.txt")
  message(FATAL_ERROR "NESRecomp sources or recursive dependencies are missing. Clone with --recurse-submodules or run: git submodule update --init --recursive")
endif()
if(NOT EXISTS "${SNESRECOMP_SOURCE_DIR}/lib/recomp-net/CMakeLists.txt" OR
   NOT EXISTS "${SNESRECOMP_SOURCE_DIR}/lib/retcomm-rbengine/CMakeLists.txt")
  message(FATAL_ERROR "SNESRecomp recursive dependencies are missing. Clone with --recurse-submodules or run: git submodule update --init --recursive")
endif()

add_executable(retro-roulette
  src/main.cpp
  src/twitch_integration.cpp
  src/twitch_integration.hpp
  src/roulette_core.cpp
  src/roulette_core.hpp
  src/game_completion.hpp
  src/invincibility.hpp
  src/rewind_config.hpp
  src/rom_catalog.cpp
  src/rom_catalog.hpp
  src/rom_patch.cpp
  src/rom_patch.hpp
  src/runner_audio_patch.cpp
  src/runner_audio_patch.hpp
  src/runner_rewind_patch.cpp
  src/runner_rewind_patch.hpp
  src/run_history.cpp
  src/run_history.hpp
  src/shared_seed.cpp
  src/shared_seed.hpp
)
target_link_libraries(retro-roulette PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Multimedia Qt6::WebSockets)
if(WIN32)
  # Build a GUI-subsystem executable so launching it from Explorer does not
  # open a blank console window behind the Qt launcher.
  set_target_properties(retro-roulette PROPERTIES WIN32_EXECUTABLE TRUE)
endif()
target_compile_definitions(retro-roulette PRIVATE
  RR_VERSION="${PROJECT_VERSION}"
  RR_NESRECOMP_SOURCE_DIR="${NESRECOMP_SOURCE_DIR}"
  RR_SUPPORT_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)
target_compile_definitions(retro-roulette PRIVATE
  RR_SNESRECOMP_SOURCE_DIR="${SNESRECOMP_SOURCE_DIR}"
  RR_SNESRECOMP_REF="${RR_SNESRECOMP_REF}"
  RR_SNES_PATCH_REVISION="${RR_SNES_PATCH_REVISION}"
)

if(MSVC)
  target_compile_options(retro-roulette PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(retro-roulette PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(roulette-core-test tests/core_test.cpp src/roulette_core.cpp src/roulette_core.hpp src/game_completion.hpp src/invincibility.hpp src/rom_catalog.cpp src/rom_catalog.hpp src/rom_patch.cpp src/rom_patch.hpp src/runner_audio_patch.cpp src/runner_audio_patch.hpp src/runner_rewind_patch.cpp src/runner_rewind_patch.hpp src/run_history.cpp src/run_history.hpp src/shared_seed.cpp src/shared_seed.hpp)
  target_include_directories(roulette-core-test PRIVATE src)
  target_compile_definitions(roulette-core-test PRIVATE RR_SUPPORT_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  if(MSVC)
    target_compile_options(roulette-core-test PRIVATE /utf-8)
  endif()
  add_test(NAME roulette-core COMMAND roulette-core-test)
  # The hosted SNES modules are C that scripts/build_snes.py writes into the
  # pinned host, so there is no library to link a C++ test against. This test
  # reads the module out of the patch and drives its state machine against a
  # fake WRAM; it needs Python and a C compiler, and skips itself when either
  # is missing rather than failing a build that never had them.
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME dkc-host-state
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/dkc_host_state_test.py)
    add_test(NAME yi-host-state
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/yi_host_state_test.py)
  endif()
endif()

install(TARGETS retro-roulette RUNTIME DESTINATION bin)
install(FILES cmake/retro_roulette_runner_audio.cmake DESTINATION share/retro-roulette/cmake COMPONENT RuntimeSupport)
# Ship the pinned NES and SNES framework source/toolchain code, not cartridge
# images. The launcher needs these sources when a player builds from their own
# exact ROM. Preserve upstream licenses and source notices.
install(DIRECTORY "${NESRECOMP_SOURCE_DIR}/" DESTINATION share/retro-roulette/nesrecomp COMPONENT RuntimeSupport
  PATTERN ".git" EXCLUDE
  PATTERN ".github" EXCLUDE
  PATTERN "docs" EXCLUDE
  PATTERN "tests" EXCLUDE
  PATTERN "x86" EXCLUDE
)
# SNES projects are scaffolded in app data from the user's exact verified ROM.
# Ship the pinned framework and project wizard, but not its git metadata,
# large validation fixtures, docs, or tests.
if(RR_HAVE_SNESRECOMP)
  install(DIRECTORY "${SNESRECOMP_SOURCE_DIR}/" DESTINATION share/retro-roulette/snesrecomp COMPONENT RuntimeSupport
    PATTERN ".git" EXCLUDE
    PATTERN ".github" EXCLUDE
    PATTERN "docs" EXCLUDE
    PATTERN "tests" EXCLUDE
    PATTERN "_triage" EXCLUDE
    PATTERN "cosim" EXCLUDE
    PATTERN "fuzz" EXCLUDE
    PATTERN "__pycache__" EXCLUDE
    PATTERN "*.pyc" EXCLUDE
    PATTERN "target" EXCLUDE
    PATTERN "x86" EXCLUDE
  )
endif()
install(FILES scripts/build_snes.py scripts/windows-build-native.ps1 DESTINATION share/retro-roulette/scripts COMPONENT RuntimeSupport)

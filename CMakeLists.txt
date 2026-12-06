cmake_minimum_required(VERSION 3.21)
project(RetroRoulette VERSION 0.24.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

# Concurrent (part of Qt Base) is used to verify imported cartridges across the
# thread pool and to import a folder of ROMs without freezing the window.
find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets Network Multimedia WebSockets Concurrent)

set(NESRECOMP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nesrecomp")
set(SNESRECOMP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/snesrecomp")
set(SEGAGENESISRECOMP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/segagenesisrecomp")
set(SONIC1RECOMP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sonicthehedgehogrecomp")
set(SONIC2RECOMP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sonicthehedgehog2recomp")
set(SONIC3KRECOMP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sonic3andknucklesrecomp")
set(GBCLLR_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/gbcllr")
# Keep in sync with the checked-in submodule gitlinks.
# Used for app-data cache keys and bootstrapping submodules in source ZIPs.
set(RR_NESRECOMP_REF "4f11ad150189d78709a3da2893e19a0045edcd6c")
set(RR_SNESRECOMP_REF "80a41241e39bfffd384506fbe7ca65b386e03050")
set(RR_SEGAGENESISRECOMP_REF "eec3e7b36af5a17d52b03c9a36b86f5bf93d026b")
set(RR_SONIC1RECOMP_REF "a405e78fc0cfb84359cfce62c59b45782d8d4f1d")
set(RR_SONIC2RECOMP_REF "7278237add61a313dac6e9c7472252471e93b7b2")
set(RR_SONIC3KRECOMP_REF "5f15cf16e3f13bda3ebd1fa8484e636544c22166")
# Game Boy engine. The launcher does not link it -- a Game Boy build is produced
# per cartridge by scripts/build_gb.py -- but RR_GBCLLR_REF is compiled in,
# because the launcher keys every GB build flavour to it and refuses a build
# from a helper pinned to a different engine.
set(RR_GBCLLR_REF "9b106fed6022183f889e809b03bf2c0f6d462280")
set(RR_SONIC1_ENGINE_REF "efd2c20fb5e2a3a10fce00906df39a25037de9d0")
set(RR_SONIC2_ENGINE_REF "7f364512879d9a13e63c1bcc7611cf907d57e9a0")
set(RR_SONIC3K_ENGINE_REF "b82c38c2bc7c009f00587ffba82af934745ce616")
# The SNES build helper patches the pinned framework at build time. Its patch
# revision is part of every SNES build flavour, so a new patch retires existing
# native builds (the library shows BUILD NATIVE again) instead of launching a
# binary that predates the fix. Read it from the helper so the two cannot drift.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_snes.py"
  "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_genesis.py"
)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_snes.py" RR_SNES_PATCH_LINES
     REGEX [[^_FRAMEWORK_PATCH_REVISION *= *"[^"]+"]])
list(LENGTH RR_SNES_PATCH_LINES RR_SNES_PATCH_COUNT)
if(NOT RR_SNES_PATCH_COUNT EQUAL 1)
  message(FATAL_ERROR "Could not read _FRAMEWORK_PATCH_REVISION from scripts/build_snes.py")
endif()
string(REGEX REPLACE [[.*"([^"]+)".*]] [[\1]] RR_SNES_PATCH_REVISION "${RR_SNES_PATCH_LINES}")
message(STATUS "SNES runtime compatibility patch: ${RR_SNES_PATCH_REVISION}")

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_genesis.py" RR_GENESIS_PATCH_LINES
     REGEX [[^_GENESIS_PATCH_REVISION *= *"[^"]+"]])
list(LENGTH RR_GENESIS_PATCH_LINES RR_GENESIS_PATCH_COUNT)
if(NOT RR_GENESIS_PATCH_COUNT EQUAL 1)
  message(FATAL_ERROR "Could not read _GENESIS_PATCH_REVISION from scripts/build_genesis.py")
endif()
string(REGEX REPLACE [[.*"([^"]+)".*]] [[\1]] RR_GENESIS_PATCH_REVISION "${RR_GENESIS_PATCH_LINES}")
message(STATUS "Genesis runtime stage hook patch: ${RR_GENESIS_PATCH_REVISION}")

# Game Boy is optional: unlike the other three consoles the launcher does not
# link its engine, and a checkout without it still builds and plays everything
# else. But a checkout that *has* the submodule must have the file the launcher
# searches for, or gameboyRoot() silently returns empty and every GB build dies
# with "engine not found" after the player pressed BUILD.
if(EXISTS "${GBCLLR_SOURCE_DIR}/.git" AND
   NOT EXISTS "${GBCLLR_SOURCE_DIR}/cmake/GBCLLRGame.cmake")
  message(FATAL_ERROR
    "third_party/gbcllr is checked out but cmake/GBCLLRGame.cmake is missing. "
    "Run: git submodule update --init --recursive")
endif()
if(NOT EXISTS "${GBCLLR_SOURCE_DIR}/cmake/GBCLLRGame.cmake")
  message(STATUS "Game Boy engine not present; Game Boy titles cannot be built")
endif()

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
if(NOT EXISTS "${SEGAGENESISRECOMP_SOURCE_DIR}/cmake/GenesisRecompRunner.cmake" OR
   NOT EXISTS "${SEGAGENESISRECOMP_SOURCE_DIR}/external/m68k-recomp-core/CMakeLists.txt" OR
   NOT EXISTS "${SEGAGENESISRECOMP_SOURCE_DIR}/external/z80-recomp-core/CMakeLists.txt" OR
   NOT EXISTS "${SEGAGENESISRECOMP_SOURCE_DIR}/external/rbengine/CMakeLists.txt" OR
   NOT EXISTS "${SEGAGENESISRECOMP_SOURCE_DIR}/external/recomp-net/CMakeLists.txt" OR
   NOT EXISTS "${SONIC1RECOMP_SOURCE_DIR}/CMakeLists.txt" OR
   NOT EXISTS "${SONIC1RECOMP_SOURCE_DIR}/recomp-ui/CMakeLists.txt" OR
   NOT EXISTS "${SONIC1RECOMP_SOURCE_DIR}/segagenesisrecomp/cmake/GenesisRecompRunner.cmake" OR
   NOT EXISTS "${SONIC1RECOMP_SOURCE_DIR}/segagenesisrecomp/external/m68k-recomp-core/CMakeLists.txt" OR
   NOT EXISTS "${SONIC1RECOMP_SOURCE_DIR}/segagenesisrecomp/external/z80-recomp-core/CMakeLists.txt" OR
   NOT EXISTS "${SONIC1RECOMP_SOURCE_DIR}/segagenesisrecomp/external/rbengine/CMakeLists.txt" OR
   NOT EXISTS "${SONIC1RECOMP_SOURCE_DIR}/segagenesisrecomp/external/recomp-net/CMakeLists.txt" OR
   NOT EXISTS "${SONIC2RECOMP_SOURCE_DIR}/CMakeLists.txt" OR
   NOT EXISTS "${SONIC2RECOMP_SOURCE_DIR}/recomp-ui/CMakeLists.txt" OR
   NOT EXISTS "${SONIC2RECOMP_SOURCE_DIR}/segagenesisrecomp/cmake/GenesisRecompRunner.cmake" OR
   NOT EXISTS "${SONIC2RECOMP_SOURCE_DIR}/segagenesisrecomp/external/m68k-recomp-core/CMakeLists.txt" OR
   NOT EXISTS "${SONIC2RECOMP_SOURCE_DIR}/segagenesisrecomp/external/z80-recomp-core/CMakeLists.txt" OR
   NOT EXISTS "${SONIC2RECOMP_SOURCE_DIR}/segagenesisrecomp/external/rbengine/CMakeLists.txt" OR
   NOT EXISTS "${SONIC2RECOMP_SOURCE_DIR}/segagenesisrecomp/external/recomp-net/CMakeLists.txt" OR
   NOT EXISTS "${SONIC3KRECOMP_SOURCE_DIR}/CMakeLists.txt" OR
   NOT EXISTS "${SONIC3KRECOMP_SOURCE_DIR}/recomp-ui/CMakeLists.txt" OR
   NOT EXISTS "${SONIC3KRECOMP_SOURCE_DIR}/segagenesisrecomp/cmake/GenesisRecompRunner.cmake" OR
   NOT EXISTS "${SONIC3KRECOMP_SOURCE_DIR}/segagenesisrecomp/external/m68k-recomp-core/CMakeLists.txt" OR
   NOT EXISTS "${SONIC3KRECOMP_SOURCE_DIR}/segagenesisrecomp/external/z80-recomp-core/CMakeLists.txt" OR
   NOT EXISTS "${SONIC3KRECOMP_SOURCE_DIR}/segagenesisrecomp/external/rbengine/CMakeLists.txt" OR
   NOT EXISTS "${SONIC3KRECOMP_SOURCE_DIR}/segagenesisrecomp/external/recomp-net/CMakeLists.txt")
  message(FATAL_ERROR "Genesis/Sonic recompilation sources or dependencies are missing. Run: python3 scripts/build.py --init-submodules (or git submodule update --init --recursive)")
endif()

add_executable(retro-roulette
  src/main.cpp
  src/twitch_integration.cpp
  src/twitch_integration.hpp
  src/viewer_effects.cpp
  src/viewer_effects.hpp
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
  src/runner_effects_patch.cpp
  src/runner_effects_patch.hpp
  src/runner_patch_scope.cpp
  src/runner_audio_patch.hpp
  src/runner_rewind_patch.cpp
  src/runner_rewind_patch.hpp
  src/run_history.cpp
  src/run_history.hpp
  src/shared_seed.cpp
  src/shared_seed.hpp
)
target_link_libraries(retro-roulette PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Multimedia Qt6::WebSockets Qt6::Concurrent)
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
  RR_GBCLLR_SOURCE_DIR="${GBCLLR_SOURCE_DIR}"
  RR_SNESRECOMP_SOURCE_DIR="${SNESRECOMP_SOURCE_DIR}"
  RR_SNESRECOMP_REF="${RR_SNESRECOMP_REF}"
  RR_SNES_PATCH_REVISION="${RR_SNES_PATCH_REVISION}"
  RR_SEGAGENESISRECOMP_SOURCE_DIR="${SEGAGENESISRECOMP_SOURCE_DIR}"
  RR_SONIC1RECOMP_SOURCE_DIR="${SONIC1RECOMP_SOURCE_DIR}"
  RR_SONIC2RECOMP_SOURCE_DIR="${SONIC2RECOMP_SOURCE_DIR}"
  RR_SONIC3KRECOMP_SOURCE_DIR="${SONIC3KRECOMP_SOURCE_DIR}"
  RR_SEGAGENESISRECOMP_REF="${RR_SEGAGENESISRECOMP_REF}"
  RR_SONIC1_ENGINE_REF="${RR_SONIC1_ENGINE_REF}"
  RR_SONIC2_ENGINE_REF="${RR_SONIC2_ENGINE_REF}"
  RR_SONIC3K_ENGINE_REF="${RR_SONIC3K_ENGINE_REF}"
  RR_GENESIS_PATCH_REVISION="${RR_GENESIS_PATCH_REVISION}"
  RR_GBCLLR_REF="${RR_GBCLLR_REF}"
)

if(MSVC)
  target_compile_options(retro-roulette PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(retro-roulette PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(roulette-core-test tests/core_test.cpp src/roulette_core.cpp src/roulette_core.hpp src/game_completion.hpp src/invincibility.hpp src/rom_catalog.cpp src/rom_catalog.hpp src/rom_patch.cpp src/rom_patch.hpp src/runner_audio_patch.cpp src/runner_audio_patch.hpp src/runner_effects_patch.cpp src/runner_effects_patch.hpp src/runner_patch_scope.cpp src/runner_patch_scope.hpp src/runner_rewind_patch.cpp src/runner_rewind_patch.hpp src/run_history.cpp src/run_history.hpp src/shared_seed.cpp src/shared_seed.hpp)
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
    add_test(NAME super-bomberman-host-state
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/super_bomberman_host_state_test.py)
    add_test(NAME arcade-snes-host-state
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/arcade_snes_host_state_test.py)
    # Per-title patch scopes: the property is that editing one title's patch
    # does not retire another title's build, and that a CORE patch still does.
    add_test(NAME patch-scopes
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/patch_scope_test.py)
    # The rr-fx runtime is C injected into the upstream host, so the patcher's
    # own unit test cannot tell whether it works. This compiles it and drives
    # it: chaos must be a pure self-inverse relabelling, lag must trail by
    # exactly N frames, a stale seq must not disturb a running effect, and a
    # ttl deadline must clear the screen on the runner's own clock.
    add_test(NAME effects-runtime
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/effects_runtime_test.py)
    # The reward catalogue and the cheer grammar: duplicate action strings would
    # make a reward unreachable, and a substring match would let "pixelated" buy
    # a pixelate.
    add_test(NAME viewer-effects
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/viewer_effects_test.py)
    # Game Boy reachability: `.gb` must be in the ROM picker, and a GB cartridge
    # must reach scripts/build_gb.py instead of the NES recompiler. Both defects
    # shipped together once and neither is visible from a successful build.
    add_test(NAME gb-launch-profile
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/gb_launch_profile_test.py)
    # The Game Boy engine patch: a pinned gbcllr that moved must fail the patch
    # loudly here rather than at a player's first build.
    add_test(NAME gb-engine-patch
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/gb_engine_patch_test.py)
    # The console effects runtime, compiled and driven. The NES runtime has its
    # own test above; this one covers the C file SNES, Genesis and GB embed.
    add_test(NAME console-effects-runtime
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner_effects_console_test.py)
    # The patch anchors. The console trees are submodules this repo does not
    # vendor, so "the anchor stopped matching" is a build break nobody sees
    # until a player buys an effect: assert the placements here instead.
    add_test(NAME snes-viewer-effects-patch
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/snes_viewer_effects_patch_test.py)
    add_test(NAME genesis-viewer-effects-patch
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/genesis_viewer_effects_patch_test.py)
    # The whole delivery chain: an effect reaches the picture only when the
    # launcher writes the file, names it to the game, the runner reads it, and
    # the build is retired when the runtime changes. An overlay card proves none
    # of that, which is exactly how "Ink Splat did nothing" shipped.
    add_test(NAME effects-delivery
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/effects_delivery_test.py)
    # Every console embeds scripts/runner_effects_console.c and caches the tree
    # it patched. The cache identity must include that file's contents, or a fix
    # to the filters is never rebuilt. It did not: the SNES key hashed only the
    # patch functions, which read the file without containing it.
    add_test(NAME effects-cache-identity
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/effects_cache_identity_test.py)
    # Wario's Woods walks the game's own scene table with RAM writes, and every
    # one of them used to be fire-and-forget: the runner's refusal was never
    # read, so a stranded round looked exactly like a game that ignores input.
    add_test(NAME wario-control-channel
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/wario_control_channel_test.py)
    # The SNES interrupt slice is what made DKC playable and is also what can put
    # a half-updated per-line scroll on screen. RR_INTERRUPT_SLICE=0 has to be a
    # real switch: the emitted C must compile in the order it is written.
    add_test(NAME interrupt-slice-switch
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/interrupt_slice_switch_test.py)
    # The OBS capture name is one setting the user reported as not working, and
    # it is spread across four console build paths with no shared place a mistake
    # would show up. This covers all four, and the alert shutdown.
    add_test(NAME capture-name
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/capture_name_test.py)
    # The hosted Super Bomberman 3 module: the intro press must stop on a bound
    # and on arrival, and the stage cell must be rewritten once and only after
    # the title screen. The module is C in the patch script, so it is compiled.
    add_test(NAME sb3-host-module
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/sb3_host_module_test.py)
    # A segfault used to leave one shell line and nothing in the log. This checks
    # the handler is installed once logging is up, that it stays async-signal-
    # safe, and then compiles it and makes it crash: the marker and a backtrace
    # must land in the file the handler was given.
    add_test(NAME crash-report
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/crash_report_test.py)
    # The install rules are the last step of the source-ZIP setup and run after
    # ctest, so a broken one looks like a failed build. One did: the Genesis game
    # trees were split out of a "name:path" string on ':', which cuts a Windows
    # path at its drive letter and made `cmake --install` look for
    # "E:/retro-roulette-main/E". This drives the real rules with paths of that
    # shape, on any host, and skips itself when cmake is unavailable.
    add_test(NAME install-rules
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/install_rules_test.py)
    # Publishing rule: no cartridge image may be tracked. The working tree is
    # allowed to hold local dumps in the ignored roms/ tree, but a dump that
    # reaches the index is one push away from being shipped.
    add_test(NAME rom-hygiene
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/rom_hygiene_test.py)
    # A .patch file is a byte-for-byte description of another file, so its line
    # endings are part of its meaning. Git for Windows (core.autocrlf=true)
    # rewrites them to CRLF on checkout and every hunk then fails to match,
    # which broke the Sonic 2 build in cmake/Sonic2CustomMusic.cmake. This checks
    # .gitattributes keeps patches unconverted, and that the build script
    # normalizes the trees a source ZIP checked out without it.
    add_test(NAME patch-line-endings
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/patch_line_endings_test.py)
    # recomp-persistence-core hard-requires a system zlib >= 1.2.9 and Windows
    # ships none, so the first Genesis game build died at configure with
    # "Could NOT find ZLIB". This checks the zlib the Genesis build provisions:
    # the pin, the source list, and that FindZLIB actually accepts the prefix it
    # builds (by configuring and linking against one for real).
    add_test(NAME genesis-zlib
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/genesis_zlib_test.py)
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
install(DIRECTORY "${SEGAGENESISRECOMP_SOURCE_DIR}/" DESTINATION share/retro-roulette/segagenesisrecomp COMPONENT RuntimeSupport
  PATTERN ".git" EXCLUDE
  PATTERN ".github" EXCLUDE
  PATTERN "tests" EXCLUDE
  PATTERN "s1disasm" EXCLUDE
  PATTERN "__pycache__" EXCLUDE
  PATTERN "*.pyc" EXCLUDE
  PATTERN "*.bin" EXCLUDE
  PATTERN "*.gen" EXCLUDE
  PATTERN "*.smd" EXCLUDE
)
# Game Boy projects are staged per cartridge in app data by scripts/build_gb.py,
# the same way SNES projects are. The engine's own submodules are part of the
# build, so they ship with it; its git metadata, docs and test trees do not.
if(EXISTS "${GBCLLR_SOURCE_DIR}/cmake/GBCLLRGame.cmake")
  install(DIRECTORY "${GBCLLR_SOURCE_DIR}/" DESTINATION share/retro-roulette/gbcllr COMPONENT RuntimeSupport
    PATTERN ".git" EXCLUDE
    PATTERN ".github" EXCLUDE
    PATTERN "docs" EXCLUDE
    PATTERN "tests" EXCLUDE
    PATTERN "__pycache__" EXCLUDE
    PATTERN "*.pyc" EXCLUDE
    PATTERN "*.gb" EXCLUDE
    PATTERN "*.gbc" EXCLUDE
  )
endif()
# The three Genesis game trees ship with the build so the launcher can stage
# them at runtime.
#
# Do NOT pair the destination name and the source path in one string and split
# on ':'. A Windows path begins with a drive letter, so
#   "sonicthehedgehogrecomp:E:/retro-roulette-main/third_party/..."
# splits into "E" and the rest of the path, and the install step then fails with
#   file INSTALL cannot find "E:/retro-roulette-main/E"
# A function takes the two values as separate arguments, so no path is ever
# parsed, and it skips a title whose tree is absent instead of failing the
# install of an otherwise complete build.
function(rr_install_genesis_game_tree _dir_name _src_dir)
  if(NOT IS_DIRECTORY "${_src_dir}")
    message(STATUS "retro-roulette: not installing ${_dir_name}, no source tree at '${_src_dir}'")
    return()
  endif()
  install(DIRECTORY "${_src_dir}/" DESTINATION "share/retro-roulette/${_dir_name}" COMPONENT RuntimeSupport
    PATTERN ".git" EXCLUDE
    PATTERN ".github" EXCLUDE
    PATTERN "tests" EXCLUDE
    PATTERN "s1disasm" EXCLUDE
    PATTERN "s2disasm" EXCLUDE
    PATTERN "skdisasm" EXCLUDE
    PATTERN "__pycache__" EXCLUDE
    PATTERN "*.pyc" EXCLUDE
    PATTERN "*.bin" EXCLUDE
    PATTERN "*.gen" EXCLUDE
    PATTERN "*.smd" EXCLUDE
  )
endfunction()

rr_install_genesis_game_tree(sonicthehedgehogrecomp "${SONIC1RECOMP_SOURCE_DIR}")
rr_install_genesis_game_tree(sonicthehedgehog2recomp "${SONIC2RECOMP_SOURCE_DIR}")
rr_install_genesis_game_tree(sonic3andknucklesrecomp "${SONIC3KRECOMP_SOURCE_DIR}")
# runner_effects_console.c and gb_engine_patch.py are read at *runtime* by the
# launcher, not only at build time: the first is embedded into every staged
# console runner, the second is applied to the gbcllr checkout. A packaged
# install that omits either one builds games with no viewer effects at all, so
# they ship with the helpers that use them.
install(FILES
  scripts/build_snes.py
  scripts/build_genesis.py
  scripts/build_gb.py
  scripts/gb_engine_patch.py
  scripts/patch_scope.py
  scripts/runner_effects_console.c
  scripts/windows-build-native.ps1
  DESTINATION share/retro-roulette/scripts COMPONENT RuntimeSupport)

# Install script for directory: /home/marcel/retro-roulette

# Set the install prefix
if(NOT DEFINED CMAKE_INSTALL_PREFIX)
  set(CMAKE_INSTALL_PREFIX "/usr/local")
endif()
string(REGEX REPLACE "/$" "" CMAKE_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")

# Set the install configuration name.
if(NOT DEFINED CMAKE_INSTALL_CONFIG_NAME)
  if(BUILD_TYPE)
    string(REGEX REPLACE "^[^A-Za-z0-9_]+" ""
           CMAKE_INSTALL_CONFIG_NAME "${BUILD_TYPE}")
  else()
    set(CMAKE_INSTALL_CONFIG_NAME "Release")
  endif()
  message(STATUS "Install configuration: \"${CMAKE_INSTALL_CONFIG_NAME}\"")
endif()

# Set the component getting installed.
if(NOT CMAKE_INSTALL_COMPONENT)
  if(COMPONENT)
    message(STATUS "Install component: \"${COMPONENT}\"")
    set(CMAKE_INSTALL_COMPONENT "${COMPONENT}")
  else()
    set(CMAKE_INSTALL_COMPONENT)
  endif()
endif()

# Install shared libraries without execute permission?
if(NOT DEFINED CMAKE_INSTALL_SO_NO_EXE)
  set(CMAKE_INSTALL_SO_NO_EXE "0")
endif()

# Is this installation the result of a crosscompile?
if(NOT DEFINED CMAKE_CROSSCOMPILING)
  set(CMAKE_CROSSCOMPILING "FALSE")
endif()

# Set path to fallback-tool for dependency-resolution.
if(NOT DEFINED CMAKE_OBJDUMP)
  set(CMAKE_OBJDUMP "/usr/bin/objdump")
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
  if(EXISTS "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/retro-roulette" AND
     NOT IS_SYMLINK "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/retro-roulette")
    file(RPATH_CHECK
         FILE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/retro-roulette"
         RPATH "")
  endif()
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/bin" TYPE EXECUTABLE FILES "/home/marcel/retro-roulette/build-all/linux-native/retro-roulette")
  if(EXISTS "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/retro-roulette" AND
     NOT IS_SYMLINK "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/retro-roulette")
    if(CMAKE_INSTALL_DO_STRIP)
      execute_process(COMMAND "/usr/bin/strip" "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/retro-roulette")
    endif()
  endif()
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "RuntimeSupport" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/share/retro-roulette/cmake" TYPE FILE FILES "/home/marcel/retro-roulette/cmake/retro_roulette_runner_audio.cmake")
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "RuntimeSupport" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/share/retro-roulette/nesrecomp" TYPE DIRECTORY FILES "/home/marcel/retro-roulette/third_party/nesrecomp/" REGEX "/\\.git$" EXCLUDE REGEX "/\\.github$" EXCLUDE REGEX "/docs$" EXCLUDE REGEX "/tests$" EXCLUDE REGEX "/x86$" EXCLUDE)
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "RuntimeSupport" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/share/retro-roulette/snesrecomp" TYPE DIRECTORY FILES "/home/marcel/retro-roulette/third_party/snesrecomp/" REGEX "/\\.git$" EXCLUDE REGEX "/\\.github$" EXCLUDE REGEX "/docs$" EXCLUDE REGEX "/tests$" EXCLUDE REGEX "/\\_triage$" EXCLUDE REGEX "/cosim$" EXCLUDE REGEX "/fuzz$" EXCLUDE REGEX "/\\_\\_pycache\\_\\_$" EXCLUDE REGEX "/[^/]*\\.pyc$" EXCLUDE REGEX "/target$" EXCLUDE REGEX "/x86$" EXCLUDE)
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "RuntimeSupport" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/share/retro-roulette/segagenesisrecomp" TYPE DIRECTORY FILES "/home/marcel/retro-roulette/third_party/segagenesisrecomp/" REGEX "/\\.git$" EXCLUDE REGEX "/\\.github$" EXCLUDE REGEX "/tests$" EXCLUDE REGEX "/s1disasm$" EXCLUDE REGEX "/\\_\\_pycache\\_\\_$" EXCLUDE REGEX "/[^/]*\\.pyc$" EXCLUDE REGEX "/[^/]*\\.bin$" EXCLUDE REGEX "/[^/]*\\.gen$" EXCLUDE REGEX "/[^/]*\\.smd$" EXCLUDE)
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "RuntimeSupport" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/share/retro-roulette/sonicthehedgehogrecomp" TYPE DIRECTORY FILES "/home/marcel/retro-roulette/third_party/sonicthehedgehogrecomp/" REGEX "/\\.git$" EXCLUDE REGEX "/\\.github$" EXCLUDE REGEX "/tests$" EXCLUDE REGEX "/s1disasm$" EXCLUDE REGEX "/s2disasm$" EXCLUDE REGEX "/skdisasm$" EXCLUDE REGEX "/\\_\\_pycache\\_\\_$" EXCLUDE REGEX "/[^/]*\\.pyc$" EXCLUDE REGEX "/[^/]*\\.bin$" EXCLUDE REGEX "/[^/]*\\.gen$" EXCLUDE REGEX "/[^/]*\\.smd$" EXCLUDE)
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "RuntimeSupport" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/share/retro-roulette/sonicthehedgehog2recomp" TYPE DIRECTORY FILES "/home/marcel/retro-roulette/third_party/sonicthehedgehog2recomp/" REGEX "/\\.git$" EXCLUDE REGEX "/\\.github$" EXCLUDE REGEX "/tests$" EXCLUDE REGEX "/s1disasm$" EXCLUDE REGEX "/s2disasm$" EXCLUDE REGEX "/skdisasm$" EXCLUDE REGEX "/\\_\\_pycache\\_\\_$" EXCLUDE REGEX "/[^/]*\\.pyc$" EXCLUDE REGEX "/[^/]*\\.bin$" EXCLUDE REGEX "/[^/]*\\.gen$" EXCLUDE REGEX "/[^/]*\\.smd$" EXCLUDE)
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "RuntimeSupport" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/share/retro-roulette/sonic3andknucklesrecomp" TYPE DIRECTORY FILES "/home/marcel/retro-roulette/third_party/sonic3andknucklesrecomp/" REGEX "/\\.git$" EXCLUDE REGEX "/\\.github$" EXCLUDE REGEX "/tests$" EXCLUDE REGEX "/s1disasm$" EXCLUDE REGEX "/s2disasm$" EXCLUDE REGEX "/skdisasm$" EXCLUDE REGEX "/\\_\\_pycache\\_\\_$" EXCLUDE REGEX "/[^/]*\\.pyc$" EXCLUDE REGEX "/[^/]*\\.bin$" EXCLUDE REGEX "/[^/]*\\.gen$" EXCLUDE REGEX "/[^/]*\\.smd$" EXCLUDE)
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "RuntimeSupport" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/share/retro-roulette/scripts" TYPE FILE FILES
    "/home/marcel/retro-roulette/scripts/build_snes.py"
    "/home/marcel/retro-roulette/scripts/build_genesis.py"
    "/home/marcel/retro-roulette/scripts/windows-build-native.ps1"
    )
endif()

string(REPLACE ";" "\n" CMAKE_INSTALL_MANIFEST_CONTENT
       "${CMAKE_INSTALL_MANIFEST_FILES}")
if(CMAKE_INSTALL_LOCAL_ONLY)
  file(WRITE "/home/marcel/retro-roulette/build-all/linux-native/install_local_manifest.txt"
     "${CMAKE_INSTALL_MANIFEST_CONTENT}")
endif()
if(CMAKE_INSTALL_COMPONENT)
  if(CMAKE_INSTALL_COMPONENT MATCHES "^[a-zA-Z0-9_.+-]+$")
    set(CMAKE_INSTALL_MANIFEST "install_manifest_${CMAKE_INSTALL_COMPONENT}.txt")
  else()
    string(MD5 CMAKE_INST_COMP_HASH "${CMAKE_INSTALL_COMPONENT}")
    set(CMAKE_INSTALL_MANIFEST "install_manifest_${CMAKE_INST_COMP_HASH}.txt")
    unset(CMAKE_INST_COMP_HASH)
  endif()
else()
  set(CMAKE_INSTALL_MANIFEST "install_manifest.txt")
endif()

if(NOT CMAKE_INSTALL_LOCAL_ONLY)
  file(WRITE "/home/marcel/retro-roulette/build-all/linux-native/${CMAKE_INSTALL_MANIFEST}"
     "${CMAKE_INSTALL_MANIFEST_CONTENT}")
endif()

# Additional clean files
cmake_minimum_required(VERSION 3.16)

if("${CONFIG}" STREQUAL "" OR "${CONFIG}" STREQUAL "Release")
  file(REMOVE_RECURSE
  "CMakeFiles/retro-roulette_autogen.dir/AutogenUsed.txt"
  "CMakeFiles/retro-roulette_autogen.dir/ParseCache.txt"
  "CMakeFiles/roulette-core-test_autogen.dir/AutogenUsed.txt"
  "CMakeFiles/roulette-core-test_autogen.dir/ParseCache.txt"
  "retro-roulette_autogen"
  "roulette-core-test_autogen"
  )
endif()

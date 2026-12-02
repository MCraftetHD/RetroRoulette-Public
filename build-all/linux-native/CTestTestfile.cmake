# CMake generated Testfile for 
# Source directory: /home/marcel/retro-roulette
# Build directory: /home/marcel/retro-roulette/build-all/linux-native
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test("roulette-core" "/home/marcel/retro-roulette/build-all/linux-native/roulette-core-test")
set_tests_properties("roulette-core" PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "/home/marcel/retro-roulette/build-all/linux-native/roulette-core-test" _BACKTRACE_TRIPLES "/home/marcel/retro-roulette/CMakeLists.txt;159;add_test;/home/marcel/retro-roulette/CMakeLists.txt;0;")
add_test("dkc-host-state" "/usr/bin/python3.14" "/home/marcel/retro-roulette/tests/dkc_host_state_test.py")
set_tests_properties("dkc-host-state" PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "" _BACKTRACE_TRIPLES "/home/marcel/retro-roulette/CMakeLists.txt;167;add_test;/home/marcel/retro-roulette/CMakeLists.txt;0;")
add_test("yi-host-state" "/usr/bin/python3.14" "/home/marcel/retro-roulette/tests/yi_host_state_test.py")
set_tests_properties("yi-host-state" PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "" _BACKTRACE_TRIPLES "/home/marcel/retro-roulette/CMakeLists.txt;169;add_test;/home/marcel/retro-roulette/CMakeLists.txt;0;")
add_test("super-bomberman-host-state" "/usr/bin/python3.14" "/home/marcel/retro-roulette/tests/super_bomberman_host_state_test.py")
set_tests_properties("super-bomberman-host-state" PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "" _BACKTRACE_TRIPLES "/home/marcel/retro-roulette/CMakeLists.txt;171;add_test;/home/marcel/retro-roulette/CMakeLists.txt;0;")
add_test("arcade-snes-host-state" "/usr/bin/python3.14" "/home/marcel/retro-roulette/tests/arcade_snes_host_state_test.py")
set_tests_properties("arcade-snes-host-state" PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "" _BACKTRACE_TRIPLES "/home/marcel/retro-roulette/CMakeLists.txt;173;add_test;/home/marcel/retro-roulette/CMakeLists.txt;0;")

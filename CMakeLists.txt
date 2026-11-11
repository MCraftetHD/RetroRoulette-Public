cmake_minimum_required(VERSION 3.21)
project(RetroRoulette VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets)

add_executable(retro-roulette
  src/main.cpp
  src/roulette_core.cpp
  src/roulette_core.hpp
)
target_link_libraries(retro-roulette PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
target_compile_definitions(retro-roulette PRIVATE RR_VERSION="${PROJECT_VERSION}")

if(MSVC)
  target_compile_options(retro-roulette PRIVATE /W4 /permissive-)
else()
  target_compile_options(retro-roulette PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(roulette-core-test tests/core_test.cpp src/roulette_core.cpp src/roulette_core.hpp)
  target_include_directories(roulette-core-test PRIVATE src)
  add_test(NAME roulette-core COMMAND roulette-core-test)
endif()

install(TARGETS retro-roulette RUNTIME DESTINATION bin)

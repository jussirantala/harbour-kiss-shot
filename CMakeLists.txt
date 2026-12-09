cmake_minimum_required(VERSION 3.16)
project(harbour-kiss-shot VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Physics and rules: no SDL, shared by the game and the headless self-test.
add_library(kscore STATIC src/physics.cpp src/game.cpp)
target_include_directories(kscore PUBLIC src)
target_compile_options(kscore PRIVATE -Wall -Wextra)

option(KS_SELFTEST "Build the headless physics/rules self-test" OFF)
if(KS_SELFTEST)
  add_executable(ks-selftest tests/selftest.cpp)
  target_link_libraries(ks-selftest PRIVATE kscore)
endif()

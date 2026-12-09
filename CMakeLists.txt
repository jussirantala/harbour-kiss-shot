cmake_minimum_required(VERSION 3.16)
project(harbour-kiss-shot VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Physics and rules: no SDL, shared by the game and the headless self-test.
# The bot searches on several threads.
find_package(Threads REQUIRED)
add_library(kscore STATIC src/physics.cpp src/game.cpp src/bot.cpp)
target_include_directories(kscore PUBLIC src)
target_compile_options(kscore PRIVATE -Wall -Wextra)
target_link_libraries(kscore PUBLIC Threads::Threads)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)

add_executable(harbour-kiss-shot
  src/main.cpp src/painter.cpp src/balls.cpp src/audio.cpp)
find_package(Threads REQUIRED)
target_link_libraries(harbour-kiss-shot PRIVATE kscore PkgConfig::SDL2 Threads::Threads)
target_compile_options(harbour-kiss-shot PRIVATE -Wall -Wextra)

option(KS_SELFTEST "Build the headless physics/rules self-test" OFF)
if(KS_SELFTEST)
  add_executable(ks-selftest tests/selftest.cpp)
  target_link_libraries(ks-selftest PRIVATE kscore)
  # Bot-vs-bot matches, also against the first bot; minutes per match, so not in ks-selftest.
  add_executable(ks-tournament tests/tournament.cpp tests/bot_v1.cpp)
  target_include_directories(ks-tournament PRIVATE tests)
  target_link_libraries(ks-tournament PRIVATE kscore)
endif()

# Packaging install rules.
include(GNUInstallDirs)
install(TARGETS harbour-kiss-shot RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES harbour-kiss-shot.desktop
  DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
foreach(_ks_icon_size 86 108 128 172)
  install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/icons/${_ks_icon_size}x${_ks_icon_size}/harbour-kiss-shot.png
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_ks_icon_size}x${_ks_icon_size}/apps)
endforeach()

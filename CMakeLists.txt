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
# Text in the system font.
pkg_check_modules(SDL2_TTF REQUIRED IMPORTED_TARGET SDL2_ttf)
# The system D-Bus tells the game when the screen blanks or locks; optional.
pkg_check_modules(DBUS IMPORTED_TARGET dbus-1)

add_executable(harbour-kiss-shot
  src/main.cpp src/painter.cpp src/balls.cpp src/audio.cpp src/mce.cpp src/table_texture.cpp)
find_package(Threads REQUIRED)
target_link_libraries(harbour-kiss-shot PRIVATE kscore PkgConfig::SDL2 PkgConfig::SDL2_TTF Threads::Threads)
target_compile_options(harbour-kiss-shot PRIVATE -Wall -Wextra)
if(DBUS_FOUND)
  target_compile_definitions(harbour-kiss-shot PRIVATE KS_HAVE_DBUS)
  target_link_libraries(harbour-kiss-shot PRIVATE PkgConfig::DBUS)
endif()

option(KS_SELFTEST "Build the headless physics/rules self-test" OFF)
if(KS_SELFTEST)
  add_executable(ks-selftest tests/selftest.cpp)
  target_link_libraries(ks-selftest PRIVATE kscore)
  # Loads the sound files like the game does and lists them (needs no audio device).
  add_executable(ks-soundcheck tools/soundcheck.cpp src/audio.cpp)
  target_include_directories(ks-soundcheck PRIVATE src)
  target_link_libraries(ks-soundcheck PRIVATE PkgConfig::SDL2)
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

# Sound recordings (and their licences) are found at runtime next to the binary.
set(KS_SOUND_FILES click1 click2 click3 click4 click5 click6 click7
  cushion1 cushion2 cushion3 cushion4 cue1 cue2 cue3 cue4
  pocket1 pocket2 pocket3 pocket4 pocket5 break1 break2)
foreach(_ks_sound ${KS_SOUND_FILES})
  install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/sounds/${_ks_sound}.wav
    DESTINATION ${CMAKE_INSTALL_DATADIR}/harbour-kiss-shot/sounds)
endforeach()
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE.md
  DESTINATION ${CMAKE_INSTALL_DATADIR}/harbour-kiss-shot)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/sounds/CREDITS.txt
  DESTINATION ${CMAKE_INSTALL_DATADIR}/harbour-kiss-shot/sounds)

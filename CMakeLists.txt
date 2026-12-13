cmake_minimum_required(VERSION 3.21)
project(musicrip LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test Multimedia)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB musicrip_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM musicrip_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(musicrip_core STATIC ${musicrip_sources})
target_include_directories(musicrip_core PUBLIC src)
target_link_libraries(musicrip_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus Qt6::Multimedia)
target_compile_options(musicrip_core PUBLIC -Wall -Wextra)

add_executable(musicrip src/main.cpp src/resources.qrc)
# The app needs to know which folder its bin/update lives in to self-update.
target_compile_definitions(musicrip PRIVATE MUSICRIP_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(musicrip PRIVATE musicrip_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(musicrip_tests tests/musicrip_tests.cpp src/resources.qrc)
target_link_libraries(musicrip_tests PRIVATE musicrip_core Qt6::Test)
add_test(NAME musicrip_tests COMMAND musicrip_tests)
set_tests_properties(musicrip_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS musicrip RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/musicrip.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/musicrip.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/musicrip)

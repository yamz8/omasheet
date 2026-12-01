cmake_minimum_required(VERSION 3.21)
project(omasheet LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
# Private zip reader, only for .xlsx. It ships with qt6-base.
set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 REQUIRED COMPONENTS CorePrivate)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omasheet_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omasheet_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omasheet_core STATIC ${omasheet_sources})
target_include_directories(omasheet_core PUBLIC src)
target_link_libraries(omasheet_core PUBLIC
  Qt6::Core Qt6::CorePrivate Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus)
target_compile_options(omasheet_core PUBLIC -Wall -Wextra)

add_executable(omasheet src/main.cpp src/resources.qrc)
# A new src/fn_*.cpp registers itself from a static initializer. A static
# library would otherwise drop that file, because nothing calls it by name.
target_link_libraries(omasheet PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,omasheet_core>")

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(omasheet_tests tests/omasheet_tests.cpp src/resources.qrc)
target_link_libraries(omasheet_tests PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,omasheet_core>" Qt6::Test)
add_test(NAME omasheet_tests COMMAND omasheet_tests)
set_tests_properties(omasheet_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omasheet RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omasheet.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omasheet.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omasheet)

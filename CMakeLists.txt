cmake_minimum_required(VERSION 3.21)
project(elve-monitor VERSION 2.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network DBus)
set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)

# Wayland blur (ext-background-effect-v1)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
set(XML ${CMAKE_SOURCE_DIR}/protocols/ext-background-effect-v1.xml)
set(HDR ${CMAKE_BINARY_DIR}/ext-background-effect-v1-client-protocol.h)
set(SRC ${CMAKE_BINARY_DIR}/ext-background-effect-v1-protocol.c)
add_custom_command(OUTPUT ${HDR} COMMAND ${WAYLAND_SCANNER} client-header ${XML} ${HDR} DEPENDS ${XML})
add_custom_command(OUTPUT ${SRC} COMMAND ${WAYLAND_SCANNER} private-code ${XML} ${SRC} DEPENDS ${XML})

add_library(elve-core STATIC
    src/collect.cpp src/runner.cpp src/theme.cpp src/blur.cpp src/widgets.cpp
    src/processes.cpp src/performance.cpp src/sessions.cpp src/system.cpp src/info.cpp
    src/mainwindow.cpp src/pages.h src/widgets.h src/theme.h ${HDR} ${SRC})
target_include_directories(elve-core PUBLIC src ${CMAKE_BINARY_DIR})
target_link_libraries(elve-core PUBLIC Qt6::Widgets Qt6::Network Qt6::DBus Qt6::GuiPrivate PkgConfig::WAYLAND)
target_compile_options(elve-core PRIVATE -Wall -Wextra)

qt_add_executable(elve-monitor src/main.cpp)
qt_add_resources(elve-monitor icons PREFIX / BASE packaging FILES packaging/elve-monitor.png)
target_link_libraries(elve-monitor PRIVATE elve-core)

option(ELVE_TESTS "Build tests" OFF)
if(ELVE_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(elve-tests tests/tests.cpp)
    target_link_libraries(elve-tests PRIVATE elve-core Qt6::Test)
    qt_add_resources(elve-tests test-icons PREFIX / BASE packaging FILES packaging/elve-monitor.png)
endif()

install(TARGETS elve-monitor DESTINATION bin)
install(FILES packaging/elve-monitor.desktop DESTINATION share/applications)
install(FILES packaging/elve-monitor.png DESTINATION share/icons/hicolor/512x512/apps)

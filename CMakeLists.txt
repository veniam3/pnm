cmake_minimum_required(VERSION 3.21)
project(PNM VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)

add_executable(pnm
    src/main.cpp
    src/core/Processor.h
    src/core/ProcessorFactory.h
    src/dsp/Processors.cpp
    src/dsp/Biquad.h
    src/dsp/Fft.h
    src/core/Engine.h
    src/core/Engine.cpp
    src/model/GraphSession.h
    src/model/GraphSession.cpp
    src/model/Presets.h
    src/model/Presets.cpp
    src/ui/Theme.h
    src/ui/Theme.cpp
    src/ui/Widgets.h
    src/ui/Widgets.cpp
    src/ui/Sidebar.h
    src/ui/Sidebar.cpp
    src/ui/Inspector.h
    src/ui/Inspector.cpp
    src/ui/NodeCanvas.h
    src/ui/NodeCanvas.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
)

target_include_directories(pnm PRIVATE src)
target_link_libraries(pnm PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets PkgConfig::PIPEWIRE)
target_compile_options(pnm PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Offline DSP self-test executable (no audio server required)
add_executable(dsp-selftest
    tests/dsp_selftest.cpp
    src/dsp/Processors.cpp
)
target_include_directories(dsp-selftest PRIVATE src)
target_link_libraries(dsp-selftest PRIVATE Qt6::Core)
target_compile_options(dsp-selftest PRIVATE -Wall -Wextra -Wno-unused-parameter)

install(TARGETS pnm RUNTIME DESTINATION bin)
install(FILES data/pnm.desktop DESTINATION share/applications)
install(FILES data/pnm.svg DESTINATION share/icons/hicolor/scalable/apps)

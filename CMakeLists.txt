# Builds the SDL3 frontend (main_sdl.cpp) as appleiie. Used by GitHub Actions
# for the MSVC Windows build (SDL3 from vcpkg, see vcpkg.json); works on Linux
# and macOS too. build.sh builds the GTK/ncurses version; msdos/ the DOS one.
cmake_minimum_required(VERSION 3.16)
project(appleiie CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static MSVC runtime: appleiie.exe needs no Visual C++ redistributable
# (pairs with the x64-windows-static vcpkg triplet, which links SDL3 in)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

find_package(SDL3 CONFIG REQUIRED)

set(APPLEIIE_SOURCES
    main_sdl.cpp
    sdl_gui.cpp
    instructions.cpp
    memory.cpp
    disk.cpp
    ppu.cpp
    speaker.cpp
    savestate.cpp
    rewind.cpp
)
if(WIN32)
    list(APPEND APPLEIIE_SOURCES res/appleiie.rc)
endif()

add_executable(appleiie WIN32 ${APPLEIIE_SOURCES})
target_include_directories(appleiie PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(WIN32)
    target_compile_definitions(appleiie PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS NOMINMAX)
endif()
if(MSVC)
    # /utf-8: the sources are UTF-8; /MP: parallel compile
    target_compile_options(appleiie PRIVATE /utf-8 /MP /W3)
else()
    target_compile_options(appleiie PRIVATE -Wall)
endif()

if(TARGET SDL3::SDL3-static)
    target_link_libraries(appleiie PRIVATE SDL3::SDL3-static)
else()
    target_link_libraries(appleiie PRIVATE SDL3::SDL3)
endif()

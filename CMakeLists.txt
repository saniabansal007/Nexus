cmake_minimum_required(VERSION 3.22)

project(forge
    VERSION 0.1.0
    DESCRIPTION "FORGE: Linux-first collaborative desktop developer environment"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(FORGE_BUILD_TESTS "Build FORGE unit and smoke tests" ON)
option(FORGE_BUILD_LABS "Build Linux/POSIX systems lab experiments" ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CompilerWarnings)

find_package(Qt6 REQUIRED COMPONENTS Core Widgets WebSockets)
qt_standard_project_setup()

add_subdirectory(src/workspace)
add_subdirectory(src/process)
add_subdirectory(src/execution)
add_subdirectory(src/execd)
add_subdirectory(src/debugd)
add_subdirectory(src/terminal)
add_subdirectory(src/debugger)
add_subdirectory(src/git)
add_subdirectory(src/collab)
add_subdirectory(src/app)

if(FORGE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(FORGE_BUILD_LABS)
    add_subdirectory(labs)
endif()

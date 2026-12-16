cmake_minimum_required(VERSION 3.20)
project(gomoku VERSION 2.0.4 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(GOMOKU_STRICT_INTEGRATION "Fail differential test if any required suite is unavailable" ON)
option(GOMOKU_BUILD_TESTS "Build and register C++ unit, differential, and regression tests" ON)

set(GOMOKU_PYTHON "" CACHE FILEPATH "Python interpreter for offline generators and tests; auto-detected when empty")
set(GOMOKU_PYTHON_REFERENCE_ROOT "" CACHE PATH "Optional directory containing the legacy gomoku Python package; auto-detected when empty")

if(NOT GOMOKU_PYTHON)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        set(GOMOKU_PYTHON "${Python3_EXECUTABLE}")
    endif()
endif()
if(NOT GOMOKU_PYTHON)
    find_program(GOMOKU_PYTHON_FALLBACK NAMES python3 python)
    if(GOMOKU_PYTHON_FALLBACK)
        set(GOMOKU_PYTHON "${GOMOKU_PYTHON_FALLBACK}")
    endif()
endif()
if(GOMOKU_BUILD_TESTS AND NOT GOMOKU_PYTHON)
    message(FATAL_ERROR "Python 3 interpreter not found for differential/book/protocol tests; pass -DGOMOKU_PYTHON=<path> or configure with -DGOMOKU_BUILD_TESTS=OFF")
endif()

if(GOMOKU_BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(engine)
add_subdirectory(protocol)

# engine/bridge is owned by the bridge teammate; include it only when present.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/engine/bridge/CMakeLists.txt")
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/engine/bridge" "${CMAKE_CURRENT_BINARY_DIR}/engine/bridge")
else()
    message(STATUS "engine/bridge/CMakeLists.txt not present; skipping bridge targets")
endif()

if(GOMOKU_BUILD_TESTS)
    add_subdirectory(tests)
endif()

cmake_minimum_required(VERSION 3.20)
project(gomoku_android_jni LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# GOMOKU_ROOT 由 Gradle 以仓库相对路径传入；独立调用时按仓库布局回退。
if(DEFINED GOMOKU_ROOT AND NOT GOMOKU_ROOT STREQUAL "")
    get_filename_component(_gomoku_root "${GOMOKU_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
else()
    get_filename_component(_gomoku_root "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
endif()

if(NOT EXISTS "${_gomoku_root}/CMakeLists.txt")
    message(FATAL_ERROR "GOMOKU_ROOT 缺少根 CMakeLists.txt: ${_gomoku_root}")
endif()
if(NOT EXISTS "${_gomoku_root}/engine/bridge/bridge.hpp")
    message(FATAL_ERROR "GOMOKU_ROOT 缺少 engine/bridge/bridge.hpp: ${_gomoku_root}")
endif()

# Android NDK/Clang 下显式保留异常与 RTTI，根引擎目标也会继承这些目录级选项。
if(ANDROID AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-fexceptions -frtti)
endif()

# 只复用根 CMake 的 gomoku_core；EXCLUDE_FROM_ALL 避免把桌面 CLI/测试目标带进 APK 构建。
add_subdirectory("${_gomoku_root}" "${CMAKE_CURRENT_BINARY_DIR}/gomoku-root" EXCLUDE_FROM_ALL)

if(NOT TARGET gomoku_core)
    message(FATAL_ERROR "根 CMake 未定义契约目标 gomoku_core")
endif()
if(NOT TARGET gomoku_bridge)
    message(FATAL_ERROR "根 CMake 未定义桥接目标 gomoku_bridge（jni_bridge.cpp 需要 gomoku::handle_json）")
endif()
set_target_properties(gomoku_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Debug APK 保留调试符号，同时优化搜索热点，避免深推以 -O0 运行。
if(ANDROID AND CMAKE_BUILD_TYPE STREQUAL "Debug"
   AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gomoku_core PRIVATE -O2)
endif()

add_library(gomoku_native SHARED jni_bridge.cpp)
target_include_directories(gomoku_native PRIVATE
    "${_gomoku_root}"
    "${_gomoku_root}/engine"
    "${_gomoku_root}/engine/include"
)
target_link_libraries(gomoku_native PRIVATE gomoku_bridge)
target_compile_features(gomoku_native PRIVATE cxx_std_20)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gomoku_native PRIVATE -Wall -Wextra -Wpedantic)
endif()
set_target_properties(gomoku_native PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

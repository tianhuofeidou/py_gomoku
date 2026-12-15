# 原生统一客户端桥接：由根 CMakeLists.txt 在定义 gomoku_core 后
# add_subdirectory(engine/bridge) 引入。不新增第三方依赖。

if(NOT TARGET gomoku_core)
    message(FATAL_ERROR "gomoku_bridge requires target gomoku_core (add_subdirectory(engine/bridge) after gomoku_core)")
endif()

add_library(gomoku_bridge STATIC
    bridge.cpp
    json.cpp
)
target_include_directories(gomoku_bridge PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(gomoku_bridge PUBLIC gomoku_core)
target_compile_features(gomoku_bridge PUBLIC cxx_std_20)
set_target_properties(gomoku_bridge PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(gomoku_bridge PRIVATE /utf-8)
endif()

if(NOT TARGET gomoku-service)
    add_executable(gomoku-service main.cpp)
    target_link_libraries(gomoku-service PRIVATE gomoku_bridge)
    if(MSVC)
        target_compile_options(gomoku-service PRIVATE /utf-8)
    endif()
endif()

if(ANDROID)
    if(NOT TARGET gomoku_bridge_jni)
        add_library(gomoku_bridge_jni SHARED bridge_jni.cpp)
        target_link_libraries(gomoku_bridge_jni PRIVATE gomoku_bridge)
        set_target_properties(gomoku_bridge_jni PROPERTIES POSITION_INDEPENDENT_CODE ON)
        if(TARGET gomoku_core)
            set_target_properties(gomoku_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
        endif()
    endif()
endif()

if(DEFINED GOMOKU_BUILD_TESTS)
    set(_gomoku_bridge_tests "${GOMOKU_BUILD_TESTS}")
elseif(DEFINED BUILD_TESTING)
    set(_gomoku_bridge_tests "${BUILD_TESTING}")
else()
    set(_gomoku_bridge_tests ON)
endif()

if(_gomoku_bridge_tests)
    enable_testing()
    add_executable(bridge_test bridge_test.cpp)
    target_link_libraries(bridge_test PRIVATE gomoku_bridge)
    target_compile_features(bridge_test PRIVATE cxx_std_20)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(bridge_test PRIVATE -UNDEBUG)
    elseif(MSVC)
        target_compile_options(bridge_test PRIVATE /utf-8)
    endif()
    add_test(NAME bridge_test COMMAND bridge_test)
    set_tests_properties(bridge_test PROPERTIES TIMEOUT 120)
endif()

if(NOT TARGET gomoku_core)
    message(FATAL_ERROR "gomoku_core must be defined before protocol/CMakeLists.txt")
endif()

add_executable(pbrain-gomoku main.cpp)
target_link_libraries(pbrain-gomoku PRIVATE gomoku_core)

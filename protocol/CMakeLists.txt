if(NOT TARGET gomoku_core)
    message(FATAL_ERROR "gomoku_core must be defined before protocol/CMakeLists.txt")
endif()

add_executable(pbrain-gomoku main.cpp)
target_link_libraries(pbrain-gomoku PRIVATE gomoku_core)

add_executable(gomoku-llm-cli "${CMAKE_CURRENT_LIST_DIR}/../gomoku_llm_cli.cpp")
target_link_libraries(gomoku-llm-cli PRIVATE gomoku_core)

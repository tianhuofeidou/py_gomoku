if(NOT TARGET gomoku_core)
    message(FATAL_ERROR "gomoku_core must be defined before tests/CMakeLists.txt")
endif()
if(NOT GOMOKU_PYTHON)
    message(FATAL_ERROR "GOMOKU_PYTHON is required to register complete tests")
endif()

add_library(gomoku_build_anchor OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/unit/build_anchor.cpp")
target_link_libraries(gomoku_build_anchor PRIVATE gomoku_core)

function(gomoku_module_test name source)
    add_executable(${name} "${source}")
    target_link_libraries(${name} PRIVATE gomoku_core)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${name} PRIVATE -UNDEBUG)
    endif()
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 120)
endfunction()

gomoku_module_test(utils_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/utils_test.cpp")
gomoku_module_test(pattern_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/pattern_test.cpp")
gomoku_module_test(state_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/state_test.cpp")
gomoku_module_test(tactical_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/tactical_test.cpp")
gomoku_module_test(ordinary_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/ordinary_test.cpp")
gomoku_module_test(backprop_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/backprop_test.cpp")
gomoku_module_test(leaf_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/leaf_test.cpp")
gomoku_module_test(book_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/book_test.cpp")
gomoku_module_test(tree_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/tree_test.cpp")
gomoku_module_test(engine_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/engine_test.cpp")
gomoku_module_test(protocol_test "${CMAKE_CURRENT_SOURCE_DIR}/unit/protocol_test.cpp")

set(_gomoku_python_env)
if(GOMOKU_PYTHON_REFERENCE_ROOT)
    set(_gomoku_python_env "${CMAKE_COMMAND}" -E env "GOMOKU_PYTHON_REFERENCE_ROOT=${GOMOKU_PYTHON_REFERENCE_ROOT}")
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/differential/differential.cpp"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/differential/generate_cases.py"
   AND (EXISTS "${CMAKE_SOURCE_DIR}/gomoku" OR GOMOKU_PYTHON_REFERENCE_ROOT))
    add_executable(gomoku_differential "${CMAKE_CURRENT_SOURCE_DIR}/differential/differential.cpp")
    target_link_libraries(gomoku_differential PRIVATE gomoku_core)

    set(_gomoku_oracle "${CMAKE_BINARY_DIR}/oracle.tsv")
    add_custom_target(gomoku_oracle
        COMMAND ${_gomoku_python_env} "${GOMOKU_PYTHON}" -B -X utf8
                "${CMAKE_CURRENT_SOURCE_DIR}/differential/generate_cases.py" "${_gomoku_oracle}"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        BYPRODUCTS "${_gomoku_oracle}"
        VERBATIM)

    add_test(NAME oracle_generation
        COMMAND ${_gomoku_python_env} "${GOMOKU_PYTHON}" -B -X utf8
                "${CMAKE_CURRENT_SOURCE_DIR}/differential/generate_cases.py" "${_gomoku_oracle}"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(oracle_generation PROPERTIES TIMEOUT 120)

    if(GOMOKU_STRICT_INTEGRATION)
        set(_gomoku_policy --strict)
    else()
        set(_gomoku_policy --partial)
    endif()
    add_test(NAME differential COMMAND gomoku_differential "${_gomoku_oracle}" ${_gomoku_policy})
    set_tests_properties(differential PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77 DEPENDS oracle_generation)
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/engine/tools/generate_book_data.py"
   AND (EXISTS "${CMAKE_SOURCE_DIR}/gomoku" OR GOMOKU_PYTHON_REFERENCE_ROOT))
    add_test(NAME book_data_check
        COMMAND ${_gomoku_python_env} "${GOMOKU_PYTHON}" -B -X utf8
                "${CMAKE_SOURCE_DIR}/engine/tools/generate_book_data.py" --check
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(book_data_check PROPERTIES TIMEOUT 120)
endif()

if(TARGET pbrain-gomoku)
    add_test(NAME protocol_smoke
        COMMAND ${_gomoku_python_env} "${GOMOKU_PYTHON}" -B -X utf8
                "${CMAKE_CURRENT_SOURCE_DIR}/regression/protocol_smoke.py" "$<TARGET_FILE:pbrain-gomoku>"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(protocol_smoke PROPERTIES TIMEOUT 120)
endif()

if(TARGET gomoku-llm-cli)
    add_test(NAME llm_cli_smoke
        COMMAND ${GOMOKU_PYTHON} -B -X utf8
                "${CMAKE_CURRENT_SOURCE_DIR}/regression/llm_cli_smoke.py"
                "$<TARGET_FILE:gomoku-llm-cli>")
    set_tests_properties(llm_cli_smoke PROPERTIES TIMEOUT 120)
endif()

set(_gomoku_modules
    utils
    pattern
    state
    tactical
    ordinary
    backprop
    leaf
    book
    tree
    engine
    protocol
)

set(_gomoku_core_headers "${CMAKE_CURRENT_SOURCE_DIR}/include/types.hpp")
set(_gomoku_core_sources)
foreach(_module IN LISTS _gomoku_modules)
    set(_header "${CMAKE_CURRENT_SOURCE_DIR}/include/${_module}/${_module}.hpp")
    set(_source "${CMAKE_CURRENT_SOURCE_DIR}/src/${_module}/${_module}.cpp")
    if(NOT EXISTS "${_header}" OR NOT EXISTS "${_source}")
        message(FATAL_ERROR "missing migrated engine module ${_module}: ${_header} / ${_source}")
    endif()
    list(APPEND _gomoku_core_headers "${_header}")
    list(APPEND _gomoku_core_sources "${_source}")
endforeach()

add_library(gomoku_core STATIC ${_gomoku_core_sources} ${_gomoku_core_headers})
target_include_directories(gomoku_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/data"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

foreach(_module IN LISTS _gomoku_modules)
    string(TOUPPER "${_module}" _macro)
    target_compile_definitions(gomoku_core PUBLIC "GOMOKU_HAVE_${_macro}=1")
endforeach()

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(gomoku_core PUBLIC -finput-charset=UTF-8 -fexec-charset=UTF-8)
    if(WIN32)
        target_link_options(gomoku_core INTERFACE -static)
    endif()
endif()

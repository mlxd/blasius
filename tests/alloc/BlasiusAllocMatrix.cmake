# SPDX-License-Identifier: Apache-2.0
#
# Allocator test matrix: run a test executable under a chosen set of
# allocators, each a CTest test labelled `alloc:<name>`.
#
#   blasius_add_alloc_matrix(TARGET <exe-target>
#                            [NAME <name>]               # default: target name
#                            [ARGS <args>...]
#                            [WORKING_DIRECTORY <dir>]
#                            [ALLOCATORS <name>...]      # default: all enabled
#                            [ENVIRONMENT <VAR=value>...]
#                            [SKIP_RETURN_CODE <n>])
#
# Tests are named `alloc:<allocator>:<name>`; `ctest -L alloc:` runs every
# matrix test, `ctest -L alloc:mimalloc` one allocator.
#
# Allocators register with blasius_register_allocator(<name> <preload> <match>);
# an empty preload means "the platform allocator, no LD_PRELOAD".

set_property(GLOBAL PROPERTY BLASIUS_ALLOC_NAMES "")

# `match` is a substring of the library file name that malloc must resolve to.
function(blasius_register_allocator name preload match)
    set_property(GLOBAL APPEND PROPERTY BLASIUS_ALLOC_NAMES ${name})
    set_property(GLOBAL PROPERTY BLASIUS_ALLOC_PRELOAD_${name} "${preload}")
    set_property(GLOBAL PROPERTY BLASIUS_ALLOC_MATCH_${name} "${match}")
endfunction()

function(blasius_add_alloc_matrix)
    cmake_parse_arguments(A "" "TARGET;NAME;WORKING_DIRECTORY;SKIP_RETURN_CODE"
                          "ARGS;ALLOCATORS;ENVIRONMENT" ${ARGN})
    if(NOT A_TARGET)
        message(FATAL_ERROR "blasius_add_alloc_matrix: TARGET is required")
    endif()
    get_property(_enabled GLOBAL PROPERTY BLASIUS_ALLOC_ENABLED)
    if(NOT _enabled)
        return()
    endif()
    if(NOT A_NAME)
        set(A_NAME ${A_TARGET})
    endif()
    if(NOT A_WORKING_DIRECTORY)
        set(A_WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    endif()
    get_property(_all GLOBAL PROPERTY BLASIUS_ALLOC_NAMES)
    if(A_ALLOCATORS)
        set(_chosen ${A_ALLOCATORS})
    else()
        set(_chosen ${_all})
    endif()
    foreach(_a IN LISTS _chosen)
        if(NOT _a IN_LIST _all)
            message(STATUS "alloc matrix: allocator '${_a}' not enabled, skipping ${A_NAME} under it")
            continue()
        endif()
        get_property(_preload GLOBAL PROPERTY BLASIUS_ALLOC_PRELOAD_${_a})
        set(_env ${A_ENVIRONMENT})
        if(_preload)
            list(PREPEND _env "LD_PRELOAD=${_preload}")
        endif()
        add_test(NAME alloc:${_a}:${A_NAME}
                 COMMAND $<TARGET_FILE:${A_TARGET}> ${A_ARGS}
                 WORKING_DIRECTORY ${A_WORKING_DIRECTORY})
        set_tests_properties(alloc:${_a}:${A_NAME} PROPERTIES
            LABELS "alloc;alloc:${_a}"
            FIXTURES_REQUIRED alloc:${_a}:active)
        if(_env)
            set_property(TEST alloc:${_a}:${A_NAME} PROPERTY ENVIRONMENT "${_env}")
        endif()
        if(NOT "${A_SKIP_RETURN_CODE}" STREQUAL "")
            set_property(TEST alloc:${_a}:${A_NAME} PROPERTY SKIP_RETURN_CODE ${A_SKIP_RETURN_CODE})
        endif()
    endforeach()
endfunction()

# One check per allocator that the preload really took effect, so a missing
# or ignored LD_PRELOAD cannot silently run the matrix on glibc.
function(blasius_add_alloc_active_checks probe_target)
    get_property(_all GLOBAL PROPERTY BLASIUS_ALLOC_NAMES)
    foreach(_a IN LISTS _all)
        get_property(_preload GLOBAL PROPERTY BLASIUS_ALLOC_PRELOAD_${_a})
        get_property(_expect GLOBAL PROPERTY BLASIUS_ALLOC_MATCH_${_a})
        add_test(NAME alloc:${_a}:active COMMAND ${probe_target} active ${_expect})
        set_tests_properties(alloc:${_a}:active PROPERTIES
            LABELS "alloc;alloc:${_a}"
            FIXTURES_SETUP alloc:${_a}:active)
        if(_preload)
            set_property(TEST alloc:${_a}:active PROPERTY ENVIRONMENT "LD_PRELOAD=${_preload}")
        endif()
    endforeach()
endfunction()

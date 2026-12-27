# SPDX-License-Identifier: Apache-2.0
#
# Provider presets and supported cells.
#
# presets/providers.toml        hand-edited facts
# presets/generated/            committed outputs of tools/gen_presets.py: the
#                               presets header, cells.json, and the registration
#                               objects' sources and target list, built by
#                               src/registration
#
# Builds never need Python: the outputs are committed. Python >= 3.11 is only
# looked for behind -DBLASIUS_REGENERATE=ON, which writes them again, and
# -DBLASIUS_ENABLE_LINT=ON, which only checks them.

add_library(blasius_presets INTERFACE)
target_include_directories(blasius_presets INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/generated>
)

set(BLASIUS_PRESETS_FACTS "${CMAKE_CURRENT_SOURCE_DIR}/providers.toml")
set(BLASIUS_PRESETS_GEN "${PROJECT_SOURCE_DIR}/tools/gen_presets.py")
set(BLASIUS_PRESETS_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/generated/provider_presets.hpp")
set(BLASIUS_PRESETS_CELLS "${CMAKE_CURRENT_SOURCE_DIR}/generated/cells.json")

# The interpreters that may regenerate: the one CMake found, then any other
# python3.<minor> >= 3.11 on PATH, then BLASIUS_REGEN_EXTRA_PYTHONS. The
# determinism test runs the generator under all of them.
set(BLASIUS_REGEN_EXTRA_PYTHONS "" CACHE STRING
    "Extra Python >= 3.11 interpreters for the regeneration determinism test")
set(BLASIUS_REGEN_MIN_PYTHONS 1 CACHE STRING
    "Distinct Python versions the determinism test must exercise (use 2 to enforce a cross-version check)")

if(BLASIUS_REGENERATE OR BLASIUS_ENABLE_LINT)
    find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
    set(_pythons "${Python3_EXECUTABLE}")
    foreach(_minor 11 12 13 14 15 16)
        find_program(BLASIUS_PYTHON3_${_minor} NAMES python3.${_minor})
        if(BLASIUS_PYTHON3_${_minor})
            list(APPEND _pythons "${BLASIUS_PYTHON3_${_minor}}")
        endif()
    endforeach()
    list(APPEND _pythons ${BLASIUS_REGEN_EXTRA_PYTHONS})
    list(REMOVE_DUPLICATES _pythons)
endif()

if(BLASIUS_REGENERATE)
    # Regenerate in place. The generator only rewrites a file whose bytes change.
    add_custom_target(blasius_regenerate_presets ALL
        COMMAND ${Python3_EXECUTABLE} -I ${BLASIUS_PRESETS_GEN}
                --facts ${BLASIUS_PRESETS_FACTS}
                --output-dir ${CMAKE_CURRENT_SOURCE_DIR}/generated
        DEPENDS ${BLASIUS_PRESETS_FACTS} ${BLASIUS_PRESETS_GEN}
        COMMENT "Regenerating provider presets and cells.json"
        VERBATIM
    )
endif()

if(BLASIUS_TESTS)
    include("${PROJECT_SOURCE_DIR}/cmake/BlasiusCells.cmake")
    include(Catch)

    # Spot-check the generated header against the measured provider facts.
    add_executable(blasius_presets_tests tests/test_provider_presets.cpp)
    target_link_libraries(blasius_presets_tests PRIVATE blasius_presets Catch2::Catch2WithMain)
    catch_discover_tests(blasius_presets_tests PROPERTIES LABELS "presets")

    # Rules against hand-picked cells. Needs no Python.
    add_test(NAME presets.cells.rules
        COMMAND ${CMAKE_COMMAND}
                -DCELLS=${BLASIUS_PRESETS_CELLS}
                -DHELPER=${PROJECT_SOURCE_DIR}/cmake/BlasiusCells.cmake
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cells.cmake)
    set_tests_properties(presets.cells.rules PROPERTIES LABELS "presets")

    # The per-cell registration helper: one test per supported cell. Provider jobs
    # use it with their own COMMAND; here a no-op command checks the plumbing on
    # the Shipped baseline of the host platform.
    blasius_register_cell_tests(
        NAME presets.cell
        FILE "${BLASIUS_PRESETS_CELLS}"
        PROVIDER shipped_baseline
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cell_env.cmake
        LABELS presets cells
        COUNT_VAR _registered)
    message(STATUS "presets: registered ${_registered} cell test(s) for the host platform")

    # The lint preset leaves BLASIUS_REGENERATE off: that option writes the committed
    # files during the build, so the determinism test could never find a stale one.
    if(BLASIUS_REGENERATE OR BLASIUS_ENABLE_LINT)
        # Regenerate with every available Python and diff against the committed
        # files. A no-op regeneration leaves the tree clean.
        add_test(NAME presets.regen.determinism
            COMMAND ${CMAKE_COMMAND}
                    -DGEN=${BLASIUS_PRESETS_GEN}
                    -DFACTS=${BLASIUS_PRESETS_FACTS}
                    -DCOMMITTED=${CMAKE_CURRENT_SOURCE_DIR}/generated
                    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/regen
                    "-DPYTHONS=${_pythons}"
                    -DMIN_VERSIONS=${BLASIUS_REGEN_MIN_PYTHONS}
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_regen.cmake)
        set_tests_properties(presets.regen.determinism PROPERTIES LABELS "lint;presets")

        add_test(NAME presets.regen.fixtures
            COMMAND ${CMAKE_COMMAND}
                    -DPYTHON=${Python3_EXECUTABLE}
                    -DGEN=${BLASIUS_PRESETS_GEN}
                    -DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests
                    -DHELPER=${PROJECT_SOURCE_DIR}/cmake/BlasiusCells.cmake
                    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/fixtures
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_generator.cmake)
        set_tests_properties(presets.regen.fixtures PROPERTIES LABELS "lint;presets")
    endif()
endif()

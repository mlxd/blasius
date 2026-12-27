# SPDX-License-Identifier: Apache-2.0
#
# Local lint harness: registers CTest tests labelled "lint". Enabled with
# -DBLASIUS_ENABLE_LINT=ON (the "lint" configure preset does this). Tools come
# from the repo venv; create it with `/usr/bin/python3 tools/ci/bootstrap.py`.
# clang-tidy is deliberately NOT wired through CMAKE_CXX_CLANG_TIDY.

set(BLASIUS_VENV "$ENV{BLASIUS_VENV}" CACHE PATH
    "Tooling venv holding clang-format, clang-tidy and reuse (default: <source>/.venv)")
if(NOT BLASIUS_VENV)
    set(BLASIUS_VENV "${PROJECT_SOURCE_DIR}/.venv" CACHE PATH "" FORCE)
endif()

find_program(BLASIUS_CLANG_TIDY clang-tidy PATHS "${BLASIUS_VENV}/bin"
             NO_DEFAULT_PATH)
find_program(BLASIUS_CLANG_FORMAT clang-format PATHS "${BLASIUS_VENV}/bin"
             NO_DEFAULT_PATH)
find_program(BLASIUS_REUSE reuse PATHS "${BLASIUS_VENV}/bin" NO_DEFAULT_PATH)
find_program(BLASIUS_SYSTEM_PYTHON python3 PATHS /usr/bin NO_DEFAULT_PATH)

foreach(_tool BLASIUS_CLANG_TIDY BLASIUS_CLANG_FORMAT BLASIUS_REUSE BLASIUS_SYSTEM_PYTHON)
    if(NOT ${_tool})
        message(FATAL_ERROR
            "${_tool} not found (venv: ${BLASIUS_VENV}). "
            "Run: /usr/bin/python3 ${PROJECT_SOURCE_DIR}/tools/ci/bootstrap.py "
            "or pass -DBLASIUS_VENV=<path>.")
    endif()
endforeach()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The public headers as a Consumer includes them. No library
# source includes blasius.hpp, redirect.h or register_provider.h, so these two
# units put every public header into the compile database for lint.clang-tidy.
# Nothing links the objects; building them also proves each header compiles
# without BLASIUS_BUILDING.
add_library(blasius_lint_headers OBJECT
    "${PROJECT_SOURCE_DIR}/src/lint/public_headers.c"
    "${PROJECT_SOURCE_DIR}/src/lint/public_headers.cpp")
target_include_directories(blasius_lint_headers PRIVATE "${PROJECT_SOURCE_DIR}/include" ${BLASIUS_GENERATED_INCLUDE_DIRS})
target_compile_features(blasius_lint_headers PRIVATE cxx_std_20)

# Hard gate: .clang-tidy over src/ and include/ from the compile database.
add_test(NAME lint.clang-tidy
    COMMAND "${BLASIUS_SYSTEM_PYTHON}" "${PROJECT_SOURCE_DIR}/tools/ci/run_clang_tidy.py"
            --clang-tidy "${BLASIUS_CLANG_TIDY}"
            --build-dir "${CMAKE_BINARY_DIR}")
add_test(NAME lint.clang-tidy-runner
    COMMAND "${BLASIUS_VENV}/bin/python" ${BLASIUS_PYTEST_ARGS}
            "${PROJECT_SOURCE_DIR}/tools/ci/test_run_clang_tidy.py")

# .clang-tidy itself: a check glob that matches nothing or an unknown option
# makes --verify-config warn (and exit non-zero), which fails this test.
add_test(NAME lint.clang-tidy-config
    COMMAND "${BLASIUS_CLANG_TIDY}" --verify-config
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
set_tests_properties(lint.clang-tidy-config PROPERTIES FAIL_REGULAR_EXPRESSION "warning:|error:")

# Hard gate: the pinned clang-format (the script checks the version against
# tools/ci/requirements-dev.txt) with --dry-run --Werror over our own C/C++
# sources, less .clang-format-ignore.
add_test(NAME lint.format
    COMMAND "${BLASIUS_SYSTEM_PYTHON}" "${PROJECT_SOURCE_DIR}/tools/ci/run_clang_format.py"
            --clang-format "${BLASIUS_CLANG_FORMAT}")

# The generator of the Fortran names reads the Reference-LAPACK that CMake fetched. With
# BLASIUS_FORTRAN_ADAPTERS=OFF it fetched none, and tools/ref_lapack.py finds one.
set(_lint_ref_lapack "")
if(blasius_ref_lapack_SOURCE_DIR)
    set(_lint_ref_lapack --ref-lapack "${blasius_ref_lapack_SOURCE_DIR}")
endif()
add_test(NAME lint.codegen
    COMMAND "${BLASIUS_SYSTEM_PYTHON}" "${PROJECT_SOURCE_DIR}/tools/ci/check_codegen.py" --venv "${BLASIUS_VENV}"
            ${_lint_ref_lapack})
# lint.codegen must not write to the tree the other lint tests read in parallel.
add_test(NAME lint.codegen-untouched
    COMMAND "${BLASIUS_VENV}/bin/python" ${BLASIUS_PYTEST_ARGS} "${PROJECT_SOURCE_DIR}/tools/ci/test_check_codegen.py"
            --venv "${BLASIUS_VENV}" --tool-python "${BLASIUS_SYSTEM_PYTHON}" ${_lint_ref_lapack})

# The same check runs in the default presets as licensing.reuse
# (cmake/Licensing.cmake).
add_test(NAME lint.reuse
    COMMAND "${BLASIUS_REUSE}" --root "${PROJECT_SOURCE_DIR}" lint)

# Hard gate: no tracked file sends its reader to a bare issue number (the
# script says what counts and which paths it leaves out).
add_test(NAME lint.private-refs
    COMMAND "${BLASIUS_SYSTEM_PYTHON}" "${PROJECT_SOURCE_DIR}/tools/ci/check_private_refs.py")
add_test(NAME lint.private-refs-matcher
    COMMAND "${BLASIUS_VENV}/bin/python" ${BLASIUS_PYTEST_ARGS}
            "${PROJECT_SOURCE_DIR}/tools/ci/test_check_private_refs.py")

# Hard gate: no assembler source, no inline instruction (ADR 0020).
add_test(NAME lint.no-assembly
    COMMAND "${BLASIUS_VENV}/bin/python" ${BLASIUS_PYTEST_ARGS} "${PROJECT_SOURCE_DIR}/tools/ci/test_no_assembly.py")

set_tests_properties(lint.clang-tidy lint.clang-tidy-runner lint.clang-tidy-config lint.format lint.codegen lint.codegen-untouched lint.reuse
                     lint.private-refs lint.private-refs-matcher lint.no-assembly
                     PROPERTIES LABELS lint)

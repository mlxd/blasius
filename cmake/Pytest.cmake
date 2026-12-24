# SPDX-License-Identifier: Apache-2.0
#
# How CTest runs BLASius's Python tests. Each one is a pytest module, and each
# CTest test runs pytest on one file or node id of it, so `ctest -L <label>`
# stays the entry point and every test keeps its name, labels and properties
# (docs/DEVELOPMENT.md, "Python tests").
#
#   BLASIUS_PYTEST_ARGS    the interpreter flags and module that start pytest:
#                          -I (no PYTHON* variables, no user site, the working
#                          directory not on sys.path) and -B (no __pycache__
#                          beside the sources). pyproject.toml's pytest table
#                          adds -p no:cacheprovider (no .pytest_cache) and -rs
#                          (each skip reason is printed, so a test whose output
#                          says BLASIUS_SKIP reports Skipped).
#   BLASIUS_PYTEST_PYTHON  the interpreter with the pinned pytest
#                          (tools/ci/requirements-dev.txt). Empty (the
#                          default): the first of these that imports pytest,
#                          so no preset needs a flag for it:
#                            1. <BLASIUS_VENV>/bin/python (the tooling venv,
#                               <source>/.venv unless given);
#                            2. in a git worktree, the main checkout's
#                               <checkout>/.venv/bin/python, where
#                               tools/ci/bootstrap.py puts the tooling venv.
#                          Only these unit tests use it. The `python` label's
#                          wheel tests still need BLASIUS_VENV itself
#                          (tests/python/CMakeLists.txt), so the sanitizer
#                          presets keep leaving them out.
#   BLASIUS_PYTEST         the two together: `${BLASIUS_PYTEST} <file>[::<node>] <options>`.
#
# blasius_add_pytest(<name> <file>[::<node>] <options>...) registers a test
# that runs BLASIUS_PYTEST; without an interpreter that has pytest, the test
# reports Skipped and says how to get one.

set(BLASIUS_PYTEST_ARGS -I -B -m pytest)

set(BLASIUS_VENV "$ENV{BLASIUS_VENV}" CACHE PATH
    "Tooling venv holding clang-tidy and reuse (default: <source>/.venv)")
if(NOT BLASIUS_VENV)
    set(BLASIUS_VENV "${PROJECT_SOURCE_DIR}/.venv" CACHE PATH "" FORCE)
endif()
set(BLASIUS_PYTEST_PYTHON "" CACHE FILEPATH
    "Python with the pinned pytest for the Python tests (default: the tooling venv's, found as cmake/Pytest.cmake says)")

if(BLASIUS_PYTEST_PYTHON)
    set(_blasius_pytest_candidates "${BLASIUS_PYTEST_PYTHON}")
else()
    set(_blasius_pytest_candidates "${BLASIUS_VENV}/bin/python")
    find_package(Git QUIET)
    if(GIT_EXECUTABLE)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${PROJECT_SOURCE_DIR}" rev-parse
                                --path-format=absolute --git-common-dir
                        OUTPUT_VARIABLE _blasius_git_common OUTPUT_STRIP_TRAILING_WHITESPACE
                        RESULT_VARIABLE _blasius_git_rc ERROR_QUIET)
        if(_blasius_git_rc EQUAL 0 AND _blasius_git_common)
            get_filename_component(_blasius_checkout "${_blasius_git_common}" DIRECTORY)
            list(APPEND _blasius_pytest_candidates "${_blasius_checkout}/.venv/bin/python")
        endif()
    endif()
endif()
list(REMOVE_DUPLICATES _blasius_pytest_candidates)
set(BLASIUS_PYTEST "")
foreach(_blasius_pytest_python IN LISTS _blasius_pytest_candidates)
    if(EXISTS "${_blasius_pytest_python}")
        execute_process(COMMAND "${_blasius_pytest_python}" -I -c "import pytest"
                        RESULT_VARIABLE _blasius_pytest_rc OUTPUT_QUIET ERROR_QUIET)
        if(_blasius_pytest_rc EQUAL 0)
            set(BLASIUS_PYTEST "${_blasius_pytest_python}" ${BLASIUS_PYTEST_ARGS})
            break()
        endif()
    endif()
endforeach()
if(NOT BLASIUS_PYTEST)
    list(JOIN _blasius_pytest_candidates ", " _blasius_pytest_python)
    message(STATUS "Python tests report Skipped: no pytest in ${_blasius_pytest_python} "
                   "(run /usr/bin/python3 tools/ci/bootstrap.py, or pass -DBLASIUS_PYTEST_PYTHON=<python>)")
endif()

function(blasius_add_pytest name)
    if(BLASIUS_PYTEST)
        add_test(NAME ${name} COMMAND ${BLASIUS_PYTEST} ${ARGN})
    else()
        add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} -E echo
                 "BLASIUS_SKIP: no pytest in ${_blasius_pytest_python}; run /usr/bin/python3 tools/ci/bootstrap.py")
        set_tests_properties(${name} PROPERTIES SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
    endif()
endfunction()

# SPDX-License-Identifier: Apache-2.0
#
# Documentation site: Sphinx (MyST Markdown) plus Breathe over Doxygen XML,
# configured in docs/conf.py. The same configuration builds on Read the Docs
# (.readthedocs.yaml), with no CMake involved.
#
#   cmake --build <build> --target blasius_docs   ->  <build>/docs/html/index.html
#                                                    and <build>/docs/blasius-docs-<version>.tar.gz
#
# The site has the API reference (public headers, docs/Doxyfile), the Internals
# section (src/, docs/Doxyfile-internals) and the Python reference (autodoc over
# python/blasius/ and its committed stub, no compiler needed).
#
# Tools: sphinx-build from the tooling venv (BLASIUS_VENV, default
# <source>/.venv, filled by tools/ci/bootstrap.py) and doxygen 1.14 or newer on
# PATH: older ones find no documentation for some of the headers' functions. An
# older one counts as missing (tools/ci/get_doxygen.py fetches a newer one). The
# target is never part of `all`, and fails when a tool is missing.
#
# CTest test docs.build (label `docs`) builds the site into <build>/docs-check
# with warnings as errors, and reports Skipped when a tool is missing.
#
# Documentation comments (docs/DEVELOPMENT.md, "Documentation comments"), also
# label `docs`:
#   docs.doxygen        `doxygen docs/Doxyfile` reports no warning: every
#                       declaration in include/blasius/ documented, every
#                       parameter too (Skipped without doxygen); the
#                       `blasius_doxygen` target runs the same check
#   docs.style          no `///`, `//!` or `/*!` in a first-party C/C++ file,
#                       and an @file block after each SPDX line
#                       (tools/ci/check_doc_style.py)
#   docs.style.planted  the check fails on a planted `///` line
#
# Examples, label `docs`:
#   docs.examples_covered          every file under examples/ is shown on a
#                                  docs page (tools/ci/check_examples_covered.py)
#   docs.examples_covered.planted  the check fails for an unshown new file
# The Python examples run under doctest in python.doctest (tests/python).
# Top level only: a parent project keeps its own `docs` target and Python.
if(NOT PROJECT_IS_TOP_LEVEL)
    return()
endif()

set(BLASIUS_VENV "$ENV{BLASIUS_VENV}" CACHE PATH
    "Tooling venv holding clang-tidy, reuse and the docs toolchain (default: <source>/.venv)")
if(NOT BLASIUS_VENV)
    set(BLASIUS_VENV "${PROJECT_SOURCE_DIR}/.venv" CACHE PATH "" FORCE)
endif()
find_program(BLASIUS_DOXYGEN doxygen)
set(_doxygen "${BLASIUS_DOXYGEN}")
if(_doxygen)
    execute_process(COMMAND "${_doxygen}" --version OUTPUT_VARIABLE _doxygen_version ERROR_QUIET)
    string(REGEX MATCH "^[0-9.]+" _doxygen_version "${_doxygen_version}")
    if(_doxygen_version VERSION_LESS 1.14)
        message(STATUS "The documentation needs doxygen 1.14 or newer; ${_doxygen} is ${_doxygen_version}")
        set(_doxygen "")
    endif()
endif()

set(_docs_common -DSRC_DIR=${PROJECT_SOURCE_DIR}
                 -DSPHINX=${BLASIUS_VENV}/bin/sphinx-build
                 -DDOXYGEN=${_doxygen} -DVERSION=${BLASIUS_VERSION})
add_custom_target(blasius_docs
    COMMAND ${CMAKE_COMMAND} ${_docs_common} -DOUT_DIR=${PROJECT_BINARY_DIR}/docs
            -DMODE=target -P ${PROJECT_SOURCE_DIR}/cmake/docs_build.cmake
    COMMENT "Building the documentation site in ${PROJECT_BINARY_DIR}/docs/html"
    USES_TERMINAL VERBATIM)

set(_doxygen_common -DSRC_DIR=${PROJECT_SOURCE_DIR} -DGENERATED_DIR=${BLASIUS_GENERATED_DIR} -DDOXYGEN=${_doxygen}
                    -P ${PROJECT_SOURCE_DIR}/cmake/docs_doxygen.cmake)
add_custom_target(blasius_doxygen
    COMMAND ${CMAKE_COMMAND} -DOUT_DIR=${PROJECT_BINARY_DIR}/doxygen -DMODE=target ${_doxygen_common}
    COMMENT "Checking the documentation comments with doxygen docs/Doxyfile"
    USES_TERMINAL VERBATIM)

if(BLASIUS_TESTS)
    add_test(NAME docs.build
             COMMAND ${CMAKE_COMMAND} ${_docs_common} -DOUT_DIR=${PROJECT_BINARY_DIR}/docs-check
                     -DMODE=test -P ${PROJECT_SOURCE_DIR}/cmake/docs_build.cmake)
    set_tests_properties(docs.build PROPERTIES
                         LABELS docs SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")

    add_test(NAME docs.doxygen
             COMMAND ${CMAKE_COMMAND} -DOUT_DIR=${PROJECT_BINARY_DIR}/doxygen-check -DMODE=test
                     ${_doxygen_common})
    set_tests_properties(docs.doxygen PROPERTIES
                         LABELS docs SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")

    # tomllib needs Python 3.11; /usr/bin/python3 is the one the generators use. macOS's
    # own is older, so a Homebrew one serves there.
    if(NOT BLASIUS_DOC_STYLE_PYTHON)
        file(GLOB _pythons /usr/local/bin/python3.1[1-9] /opt/homebrew/bin/python3.1[1-9])
        list(PREPEND _pythons /usr/bin/python3)
        foreach(_python IN LISTS _pythons)
            execute_process(COMMAND ${_python} -c "import tomllib" RESULT_VARIABLE _rc OUTPUT_QUIET ERROR_QUIET)
            if(_rc EQUAL 0)
                set(BLASIUS_DOC_STYLE_PYTHON ${_python} CACHE FILEPATH "Python >= 3.11 for the documentation checks" FORCE)
                break()
            endif()
        endforeach()
    endif()
    if(BLASIUS_DOC_STYLE_PYTHON)
        set(_style ${PROJECT_SOURCE_DIR}/tools/ci/check_doc_style.py)
        add_test(NAME docs.style COMMAND ${BLASIUS_DOC_STYLE_PYTHON} ${_style})
        # A file in the old style: the check must reject it.
        set(_planted ${PROJECT_BINARY_DIR}/docs-style/planted.h)
        file(WRITE ${_planted}
             # Split so that `reuse lint` does not read this line as a tag.
             "/* SPDX-" "License-Identifier: Apache-2.0 */\n"
             "/**\n * @file planted.h\n * @brief A planted old-style comment.\n */\n"
             "/// An old-style comment the check must reject.\n"
             "int planted(void);\n")
        add_test(NAME docs.style.planted COMMAND ${BLASIUS_DOC_STYLE_PYTHON} ${_style} ${_planted})
        set_tests_properties(docs.style.planted PROPERTIES
                             PASS_REGULAR_EXPRESSION "planted.h:6: use /\\*\\* \\*/ or")
        set_tests_properties(docs.style docs.style.planted PROPERTIES LABELS docs)

        set(_covered ${PROJECT_SOURCE_DIR}/tools/ci/check_examples_covered.py)
        add_test(NAME docs.examples_covered COMMAND ${BLASIUS_DOC_STYLE_PYTHON} ${_covered})
        add_test(NAME docs.examples_covered.planted
                 COMMAND ${BLASIUS_DOC_STYLE_PYTHON} ${_covered} --extra examples/internal/planted_example.c)
        set_tests_properties(docs.examples_covered.planted PROPERTIES
                             PASS_REGULAR_EXPRESSION "examples/internal/planted_example.c: not shown")
        set_tests_properties(docs.examples_covered docs.examples_covered.planted PROPERTIES LABELS docs)
    endif()
endif()

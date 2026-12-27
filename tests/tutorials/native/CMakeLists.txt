# SPDX-License-Identifier: Apache-2.0
#
# The C, C++, Fortran and Rust tutorials: each program (examples/tutorials) is built against an
# installed BLASius as a user builds it, run, and checked against a solution that uses no BLAS. Then
# the commands of its page (docs/tutorials) run in order, and print what the page shows (label tutorials):
#
#   tutorials.c                   the C program, with CMake and with pkg-config
#   tutorials.cpp                 the C++ program, which also changes library while it runs
#   tutorials.fortran.<compiler>  the Fortran program, with flang and with gfortran
#   tutorials.demos               the demo in examples/demos, which takes times, so it runs alone
#   tutorials.rust                the Rust program, on an installed BLASius and on the wheel
#
# A Fortran compiler that is missing, or a tooling venv without scipy-openblas32, reports Skipped.
#
# tutorials.rust is opt-in, -DBLASIUS_TEST_RUST=ON: it needs cargo, and the network for the crates of
# the first run. It takes the wheel of the `python` tests, so it needs their tooling venv too, and has
# their label, which the default presets leave out. Without the option it reports Skipped. With it, a
# missing cargo is a configure error.

option(BLASIUS_TEST_RUST "Test the Rust tutorial (needs cargo, and the network once)" OFF)

# The programs need the standard names and an ordinary install; a sanitised libblasius would need
# its runtime linked into each of them.
if(CMAKE_CROSSCOMPILING OR NOT UNIX OR NOT BLASIUS_SHARED OR NOT BLASIUS_BASELINE_LINK STREQUAL "shared"
   OR BLASIUS_WHEEL_LAYOUT OR CMAKE_C_FLAGS MATCHES "-fsanitize=")
    if(BLASIUS_TEST_RUST)
        message(FATAL_ERROR "BLASIUS_TEST_RUST: this build can't run it. It needs a native, shared libblasius with "
                            "the Shipped baseline beside it, and no sanitizer")
    endif()
    return()
endif()

function(_blasius_add_tutorial_test name file)
    blasius_add_pytest(tutorials.${name} ${CMAKE_CURRENT_SOURCE_DIR}/test_${file}.py
        --main-build ${PROJECT_BINARY_DIR} --baseline $<TARGET_FILE_DIR:blasius>/blasius
        --work ${CMAKE_CURRENT_BINARY_DIR}/work-${name} --cc ${CMAKE_C_COMPILER} --cxx ${CMAKE_CXX_COMPILER} ${ARGN})
    set_tests_properties(tutorials.${name} PROPERTIES LABELS "tutorials;package"
                         SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 1200)
endfunction()

_blasius_add_tutorial_test(c c)
_blasius_add_tutorial_test(cpp cpp)
_blasius_add_tutorial_test(demos demos)
set_tests_properties(tutorials.demos PROPERTIES RUN_SERIAL TRUE)

if(BLASIUS_HAVE_FORTRAN_NAMES)
    set(_compilers gfortran)
    if(NOT APPLE) # pip has no Flang for macOS on Intel
        list(PREPEND _compilers flang)
    endif()
    foreach(_compiler IN LISTS _compilers)
        _blasius_add_tutorial_test(fortran.${_compiler} fortran --fc ${_compiler})
    endforeach()
endif()

if(BLASIUS_TEST_RUST)
    find_program(BLASIUS_CARGO cargo DOC "cargo, for the test of the Rust tutorial")
    if(NOT BLASIUS_CARGO)
        message(FATAL_ERROR "BLASIUS_TEST_RUST: no cargo on PATH. Install Rust, name cargo with "
                            "-DBLASIUS_CARGO=<path>, or turn the option off")
    endif()
    _blasius_add_tutorial_test(rust rust --cargo ${BLASIUS_CARGO}
        --wheel-state ${PROJECT_BINARY_DIR}/tests/python/work/abi3.json)
    set_tests_properties(tutorials.rust PROPERTIES FIXTURES_REQUIRED blasius_wheel)
else()
    add_test(NAME tutorials.rust COMMAND ${CMAKE_COMMAND} -E echo
             "BLASIUS_SKIP: the Rust tutorial is not tested; turn it on with -DBLASIUS_TEST_RUST=ON")
    set_tests_properties(tutorials.rust PROPERTIES SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
endif()
set_tests_properties(tutorials.rust PROPERTIES LABELS "tutorials;python")

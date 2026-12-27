# SPDX-License-Identifier: Apache-2.0
#
# The sources the build generates: the routine tables, the headers and C++ made from them, the
# Fortran entry points' signatures, the Fortran modules and the Fortran Adapters' code. They are
# large, so the repository holds their generators (tools/gen_*.py) and not the files. An installed
# BLASius has the files.
#
# tools/generate_sources.py writes them at configure time, when the pin-table hash and src/compat
# read the tables. A change to a generator or to what it reads configures again; files whose bytes
# stay the same are not touched, so nothing is rebuilt for it.
#
# Needs Python 3.9 or newer, standard library only: python3 on PATH, or the one BLASIUS_PYTHON_EXE
# names. Included after BlasiusRefLapack.cmake. Sets
#
#   BLASIUS_GENERATED_DIR           <build>/generated, laid out like the source tree
#   BLASIUS_GENERATED_INCLUDE_DIRS  for the public headers: they name the tables beside them, so
#                                   both include/ and include/blasius/
#   BLASIUS_GENERATED_SOURCE_DIRS   for the library's own sources ("generated/x" in src/<part>)
#   BLASIUS_HAVE_FORTRAN_NAME_MODULES  whether blasius_lp64 and blasius_ilp64 are there; they need
#                                   Reference-LAPACK

set(BLASIUS_PYTHON_EXE "" CACHE FILEPATH "Python 3.9 or newer that generates sources during configure (default: python3 on PATH)")

# The first of the candidates that is Python 3.9 or newer. Plain variables: a parent project's own
# search for Python is left alone.
function(_blasius_find_python out)
    if(BLASIUS_PYTHON_EXE)
        set(_candidates "${BLASIUS_PYTHON_EXE}")
    else()
        # scikit-build-core names the interpreter it builds a wheel for.
        set(_candidates ${Python_EXECUTABLE} ${Python3_EXECUTABLE})
        foreach(_name IN ITEMS python3 python python3.14 python3.13 python3.12 python3.11 python3.10 python3.9)
            find_program(_found NAMES ${_name} NO_CACHE)
            if(_found)
                list(APPEND _candidates "${_found}")
            endif()
            unset(_found)
        endforeach()
    endif()
    foreach(_python IN LISTS _candidates)
        execute_process(COMMAND "${_python}" -c "import sys; sys.exit(sys.version_info < (3, 9))"
                        RESULT_VARIABLE _rc OUTPUT_QUIET ERROR_QUIET)
        if(_rc EQUAL 0)
            set(${out} "${_python}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    if(BLASIUS_PYTHON_EXE)
        message(FATAL_ERROR "BLASIUS_PYTHON_EXE is not Python 3.9 or newer:\n  ${BLASIUS_PYTHON_EXE}")
    endif()
    message(FATAL_ERROR "BLASius generates part of its sources and needs Python 3.9 or newer for it. "
            "Install Python, or name one with -DBLASIUS_PYTHON_EXE=<path to python3>.")
endfunction()

set(BLASIUS_GENERATED_DIR ${PROJECT_BINARY_DIR}/generated)
set(BLASIUS_GENERATED_INCLUDE_DIRS ${BLASIUS_GENERATED_DIR}/include ${BLASIUS_GENERATED_DIR}/include/blasius)
set(BLASIUS_GENERATED_SOURCE_DIRS ${BLASIUS_GENERATED_DIR}/src ${BLASIUS_GENERATED_DIR}/src/mgr
    ${BLASIUS_GENERATED_DIR}/src/lapacke_adapter ${BLASIUS_GENERATED_DIR}/src/cblas_adapter)

_blasius_find_python(_blasius_python)
set(_blasius_generate "${_blasius_python}" -B ${PROJECT_SOURCE_DIR}/tools/generate_sources.py --out ${BLASIUS_GENERATED_DIR})
set(BLASIUS_HAVE_FORTRAN_NAME_MODULES OFF)
if(blasius_ref_lapack_SOURCE_DIR)
    list(APPEND _blasius_generate --ref-lapack ${blasius_ref_lapack_SOURCE_DIR})
    set(BLASIUS_HAVE_FORTRAN_NAME_MODULES ON)
endif()
execute_process(COMMAND ${_blasius_generate}
                RESULT_VARIABLE _blasius_rc OUTPUT_VARIABLE _blasius_out ERROR_VARIABLE _blasius_err
                OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT _blasius_rc EQUAL 0)
    message(FATAL_ERROR "BLASius: generating sources with ${_blasius_python} failed:\n${_blasius_err}")
endif()
message(STATUS "BLASius: ${_blasius_out} (${_blasius_python})")

file(GLOB _blasius_generators CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/tools/gen*.py)
file(GLOB _blasius_generator_inputs CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/include/blasius/blasius*.h)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             ${_blasius_generators} ${_blasius_generator_inputs} ${PROJECT_SOURCE_DIR}/tools/ref_lapack.py
             ${PROJECT_SOURCE_DIR}/include/ref_headers/cblas.h ${PROJECT_SOURCE_DIR}/include/ref_headers/lapacke.h)

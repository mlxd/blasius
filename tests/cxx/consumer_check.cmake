# SPDX-License-Identifier: Apache-2.0
#
# cmake -DSRC_DIR=<repo> -DLIB=<libblasius.so> -DWORK_DIR=<dir>
#       -DSWAP_PROVIDER_A=<fixture> -DCOMPILER=<c++ compiler> -DSTD=<c++20|c++23>
#       [-DHAVE_BASELINE=0|1] [-DEXTRA_FLAGS=<flags>] -P consumer_check.cmake
#
# The C++ wrapper's Consumer contract: tests/cxx/consumer_all.cpp,
# which uses every wrapper function, is compiled by COMPILER at STD with
# -fno-exceptions and linked against libblasius alone. Then:
#   - nm on the object: every symbol it needs from libblasius is an exported
#     C function (blasius_*, not a C++ name), and it needs no out-of-line
#     blasius:: C++ symbol from anywhere;
#   - the executable's only BLASius dependency is libblasius;
#   - it runs and its own checks pass.
# Prints BLASIUS_SKIP (CTest SKIP_REGULAR_EXPRESSION) when COMPILER is not installed.
cmake_minimum_required(VERSION 3.24)

foreach(v SRC_DIR GENERATED_DIR LIB WORK_DIR SWAP_PROVIDER_A COMPILER STD)
    if(NOT DEFINED ${v})
        message(FATAL_ERROR "consumer_check: ${v} is required")
    endif()
endforeach()
if(NOT DEFINED HAVE_BASELINE)
    set(HAVE_BASELINE 1)
endif()

find_program(_cxx NAMES ${COMPILER})
if(NOT _cxx)
    message("BLASIUS_SKIP: ${COMPILER} is not installed")
    return()
endif()
include(${CMAKE_CURRENT_LIST_DIR}/../shared_object.cmake)

file(REMOVE_RECURSE ${WORK_DIR})
file(MAKE_DIRECTORY ${WORK_DIR})
separate_arguments(_extra UNIX_COMMAND "${EXTRA_FLAGS}")

# Does this compiler's standard library give std::expected at STD? The same
# test as blasius_expected.hpp; the consumer asserts the header agrees.
file(WRITE ${WORK_DIR}/probe.cpp "#include <version>\n"
     "#if !(defined(__cpp_lib_expected) && __cpp_lib_expected >= 202211L)\n#error no std::expected\n#endif\n")
execute_process(COMMAND ${_cxx} -std=${STD} -fsyntax-only ${WORK_DIR}/probe.cpp RESULT_VARIABLE _probe OUTPUT_QUIET ERROR_QUIET)
if(_probe EQUAL 0)
    set(_std_expected 1)
else()
    set(_std_expected 0)
endif()
if(_std_expected)
    message(STATUS "${COMPILER} -std=${STD}: blasius::expected must be std::expected")
else()
    message(STATUS "${COMPILER} -std=${STD}: blasius::expected must be BLASius's own")
endif()

set(_obj ${WORK_DIR}/consumer_all.o)
set(_exe ${WORK_DIR}/consumer_all)
execute_process(
    COMMAND ${_cxx} -std=${STD} -fno-exceptions -Wall -Wextra -Wpedantic -Werror ${_extra}
            -I${SRC_DIR}/include -I${GENERATED_DIR}/include -I${GENERATED_DIR}/include/blasius
            "-DSWAP_PROVIDER_A=\"${SWAP_PROVIDER_A}\"" -DEXPECT_STD_EXPECTED=${_std_expected}
            -DHAVE_BASELINE=${HAVE_BASELINE}
            -c ${SRC_DIR}/tests/cxx/consumer_all.cpp -o ${_obj}
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "compile failed (${rc}):\n${out}${err}")
endif()

get_filename_component(_libdir ${LIB} DIRECTORY)
execute_process(
    COMMAND ${_cxx} ${_extra} ${_obj} ${LIB} -Wl,-rpath,${_libdir} -o ${_exe}
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "link against libblasius alone failed (${rc}):\n${out}${err}")
endif()

# What libblasius defines, and what the object needs.
so_exports(${LIB} _lib_syms)
so_undefined(${_obj} _obj_syms)
set(_from_lib "")
set(_bad "")
foreach(sym IN LISTS _obj_syms)
    # An out-of-line blasius:: C++ symbol would mean the wrapper is not header-only.
    if(sym MATCHES "^_ZN?K?7blasius" OR sym MATCHES "^_ZN[0-9]*7blasius")
        list(APPEND _bad "${sym} (a blasius:: C++ symbol)")
        continue()
    endif()
    if(sym IN_LIST _lib_syms)
        if(NOT sym MATCHES "^blasius_[A-Za-z0-9_]+$")
            list(APPEND _bad "${sym} (defined by libblasius but not an exported C function)")
        else()
            list(APPEND _from_lib "${sym}")
        endif()
    elseif(sym MATCHES "^blasius_")
        list(APPEND _bad "${sym} (a blasius_ name libblasius does not export)")
    endif()
endforeach()
if(_bad)
    list(JOIN _bad "\n  " _bad_text)
    message(FATAL_ERROR "the Consumer references libblasius beyond its exported C functions:\n  ${_bad_text}")
endif()
list(LENGTH _from_lib _n)
if(_n LESS 30)
    message(FATAL_ERROR "only ${_n} libblasius references; the consumer should use every wrapper function")
endif()
list(SORT _from_lib)
list(JOIN _from_lib " " _from_text)
message(STATUS "${_n} references into libblasius, all exported C functions: ${_from_text}")

# Its only BLASius dependency is libblasius.
so_needed(${_exe} _needed)
list(FILTER _needed INCLUDE REGEX "blasius")
list(LENGTH _needed _nn)
if(NOT _nn EQUAL 1 OR NOT _needed MATCHES "^libblasius\\.")
    message(FATAL_ERROR "expected exactly one BLASius dependency (libblasius), got: ${_needed}")
endif()
message(STATUS "needed: ${_needed}")

# It runs, configured only by the test itself.
execute_process(COMMAND ${CMAKE_COMMAND} -E env --unset=BLASIUS_DENSE_PROVIDER --unset=BLASIUS_CONFIG ${_exe}
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
message(STATUS "${out}${err}")
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "consumer_all failed (${rc})")
endif()

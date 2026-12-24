# SPDX-License-Identifier: Apache-2.0
#
# BLASius beside another library that forwards BLAS calls: libblastrampoline and
# FlexiBLAS (`ctest -L coexistence`). Both live in one process, in both load
# orders, and each side's calls must reach its own provider (test_coexistence.cpp).
#
#   coexistence.<peer>.<peer_first|blasius_first>.<global|local>[.<backend>]
#   coexistence.<peer>.real_<lp64|ilp64>.<order>   BLASius on the installed OpenBLAS
#   coexistence.<peer>.control                    without BLASius: the calls are taken
#
# A test skips where its library is not installed. Distributions without
# FlexiBLAS: tests/coexistence/run_flexiblas_fedora.sh. To name a library
# that the loader does not find by itself:
#   -DBLASIUS_TEST_LBT=<julia>/lib/julia/libblastrampoline.so.5
#   -DBLASIUS_TEST_FLEXIBLAS=/opt/flexiblas/lib/libflexiblas.so.3    (and _FLEXIBLAS64)
# FlexiBLAS is LGPL. Nothing here reads, links or copies any part of it: an
# installed copy is opened by name and called through the standard routines.
set(BLASIUS_TEST_LBT "libblastrampoline.so.5" CACHE STRING "libblastrampoline for the coexistence tests: a path, or a name the loader finds")
set(BLASIUS_TEST_FLEXIBLAS "libflexiblas.so.3" CACHE STRING "FlexiBLAS with 32-bit integers for the coexistence tests: a path or a name")
set(BLASIUS_TEST_FLEXIBLAS64 "libflexiblas64.so.3" CACHE STRING "FlexiBLAS with 64-bit integers for the coexistence tests: a path or a name")

# These stand for ordinary builds of other projects: never instrumented by a
# sanitizer preset, and calling their own names through the PLT.
function(_coexist_library target source int)
    add_library(${target} SHARED ${source})
    target_compile_definitions(${target} PRIVATE "BLAS_INT=${int}" ${ARGN})
    target_compile_options(${target} PRIVATE -O2 -Wall -Wextra -Werror -fno-builtin -fsemantic-interposition -fno-sanitize=all)
    set_target_properties(${target} PROPERTIES C_VISIBILITY_PRESET default)
    target_link_options(${target} PRIVATE -Wl,-z,lazy)
endfunction()

# The `64_` names of the routines provider.c and plain_consumer.c spell plainly.
set(_names64 dgemm_=dgemm_64_ cblas_dgemm=cblas_dgemm64_ cblas_ddot=cblas_ddot64_ isamax_=isamax_64_ sdot_=sdot_64_ zdotc_=zdotc_64_)

# a, b: BLASius's providers. c, d: what libblastrampoline forwards to.
_coexist_library(coexist_a32 provider.c int TAG=1001)
_coexist_library(coexist_b32 provider.c int TAG=1002)
_coexist_library(coexist_a64 provider.c "long long" TAG=1003 ${_names64})
_coexist_library(coexist_b64 provider.c "long long" TAG=1004)
_coexist_library(coexist_c32 provider.c int TAG=2001)
_coexist_library(coexist_d32 provider.c int TAG=2002)
_coexist_library(coexist_c64 provider.c "long long" TAG=2003 ${_names64})
_coexist_library(coexist_d64 provider.c "long long" TAG=2004 ${_names64})

# The other side's Consumers, needing their library by its soname.
function(_coexist_plain target soname int)
    if(NOT TARGET ${target}_stub)
        _coexist_library(${target}_stub link_stub.c int ${ARGN})
        set_target_properties(${target}_stub PROPERTIES NO_SONAME ON)
        target_link_options(${target}_stub PRIVATE -Wl,-soname,${soname})
    endif()
    _coexist_library(${target} plain_consumer.c "${int}" ${ARGN})
    target_link_libraries(${target} PRIVATE ${target}_stub)
    target_link_options(${target} PRIVATE -Wl,--no-as-needed)
    # No run path to the stub: the loader must take the real library.
    set_target_properties(${target} PROPERTIES SKIP_BUILD_RPATH ON)
endfunction()
_coexist_plain(coexist_plain_lbt32 libblastrampoline.so.5 int)
_coexist_plain(coexist_plain_lbt64 libblastrampoline.so.5 "long long" ${_names64})
_coexist_plain(coexist_plain_flexiblas32 libflexiblas.so.3 int)
_coexist_plain(coexist_plain_flexiblas64 libflexiblas64.so.3 "long long")

add_library(coexist_blasius_consumer SHARED blasius_consumer.cpp)
target_compile_definitions(coexist_blasius_consumer PRIVATE BLASIUS_PREFIXED $<$<BOOL:${BLASIUS_HAVE_FORTRAN_NAMES}>:COEXIST_FORTRAN_NAMES>)
target_link_libraries(coexist_blasius_consumer PRIVATE BLASius::blasius)

# The driver links neither side: it opens both, in the order under test.
add_executable(blasius_coexistence_test test_coexistence.cpp)
target_link_libraries(blasius_coexistence_test PRIVATE ${CMAKE_DL_LIBS})
target_compile_definitions(blasius_coexistence_test PRIVATE
    COEXIST_BLASIUS_CONSUMER="$<TARGET_FILE:coexist_blasius_consumer>"
    $<$<NOT:$<STREQUAL:${BLASIUS_BASELINE_LINK},none>>:COEXIST_SHIPPED_BASELINE>)
add_dependencies(blasius_coexistence_test coexist_blasius_consumer)
foreach(_lib IN ITEMS a32 b32 a64 b64 c32 d32 c64 d64 plain_lbt32 plain_lbt64 plain_flexiblas32 plain_flexiblas64)
    string(TOUPPER ${_lib} _uc)
    target_compile_definitions(blasius_coexistence_test PRIVATE COEXIST_${_uc}="$<TARGET_FILE:coexist_${_lib}>")
    add_dependencies(blasius_coexistence_test coexist_${_lib})
endforeach()

function(_coexist_test name scenario peer order scope)
    string(TOUPPER ${peer} _uc)
    add_test(NAME coexistence.${peer}.${name} COMMAND blasius_coexistence_test ${scenario} ${peer} "${BLASIUS_TEST_${_uc}}" ${order} ${scope} ${ARGN})
    set_tests_properties(coexistence.${peer}.${name} PROPERTIES LABELS "coexistence;isolation" SKIP_RETURN_CODE 77)
    if(CMAKE_C_FLAGS MATCHES "-fsanitize=")
        # The sanitizer runtimes refuse RTLD_DEEPBIND, which libblastrampoline uses unless told not to.
        set_tests_properties(coexistence.${peer}.${name} PROPERTIES ENVIRONMENT "LBT_USE_RTLD_DEEPBIND=0")
    endif()
endfunction()

foreach(_order IN ITEMS peer_first blasius_first)
    foreach(_scope IN ITEMS global local)
        _coexist_test(${_order}.${_scope} serve lbt ${_order} ${_scope})
        # FlexiBLAS on each of two providers of its own.
        foreach(_backend IN ITEMS NETLIB OPENBLAS-SERIAL)
            string(TOLOWER ${_backend} _lc)
            _coexist_test(${_order}.${_scope}.${_lc} serve flexiblas ${_order} ${_scope} ${_backend})
            string(REPLACE SERIAL SERIAL64 _backend64 ${_backend})
            _coexist_test(${_order}.${_scope}.${_lc} serve flexiblas64 ${_order} ${_scope} ${_backend64})
        endforeach()
    endforeach()
    # FlexiBLAS on OPENBLAS-SERIAL: the very library file BLASius's `openblas` finds on Fedora.
    foreach(_width IN ITEMS lp64 ilp64)
        _coexist_test(real_${_width}.${_order} real_${_width} lbt ${_order} global)
        _coexist_test(real_${_width}.${_order} real_${_width} flexiblas ${_order} global OPENBLAS-SERIAL)
        _coexist_test(real_${_width}.${_order} real_${_width} flexiblas64 ${_order} global OPENBLAS-SERIAL64)
    endforeach()
endforeach()
foreach(_peer IN ITEMS lbt flexiblas flexiblas64)
    _coexist_test(control control ${_peer} peer_first global)
endforeach()
_coexist_test(real_control real_control lbt peer_first global)

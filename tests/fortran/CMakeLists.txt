# SPDX-License-Identifier: Apache-2.0
#
# The Fortran entry points under real Fortran callers; label fortran_names. A
# compiler or provider this machine lacks is reported as Skipped.
#
#   fortran_names.provider.<provider>.<width>
#       which routines of the table the provider has (check_provider_names.py)
#   fortran_names.blas_testing.<fc>.<provider>.<width>
#       Reference-LAPACK's BLAS/TESTING programs through libblasius_fortran.a and
#       libblasius, against the same programs linked to the provider directly
#       (check_blas_testing.py)
#   fortran_names.lapack_testing.<fc>.<provider>.<width>.<real|complex>
#       the same for its LAPACK programs, TESTING (check_lapack_testing.py). Label
#       `slow` too. They share the programs that the ctest fixture
#       fortran_names.lapack_programs.<fc>.<width> compiles, and run side by side.
#   dropin.blas_testing.<provider>.<width>
#   dropin.lapack_testing.<provider>.<width>.<real|complex>
#       both of these with gfortran's programs linked to the drop-in libblas.so.3 and
#       liblapack.so.3 (docs/DROP_IN_SYSTEM.md) in place of the archive; label `dropin`
#   fortran_names.arpack.<fc>.<width>
#       arpack-ng, built on the plain names, runs its own tests (check_arpack.py);
#       `slow`
#
# <fc> is gfortran or flang, <provider> baseline, openblas or mkl, <width> lp64 or
# ilp64. On macOS <fc> is gfortran, when configure finds one, and <provider> is
# baseline or accelerate. Not there: flang (pip has none for macOS on Intel), openblas
# (Homebrew's is one width, outside the linker's search path), mkl (Linux only), the
# drop-in libraries (ELF only) and arpack-ng (its check reads ELF symbols).
#
# Providers other than the Shipped baseline come from cache variables:
#   -DBLASIUS_TEST_OPENBLAS_LP64=/usr/lib/libopenblas.so.0        (found by default)
#   -DBLASIUS_TEST_OPENBLAS_ILP64=/usr/lib/libopenblas_64.so.0    (found by default; plain names)
#   -DBLASIUS_TEST_MKL_RT=<venv>/lib/libmkl_rt.so.3               (`pip install mkl` in a venv)
# and arpack-ng as its release archive:
#   -DBLASIUS_TEST_ARPACK=<3.9.1.tar.gz>                          (the address is in check_arpack.py)
# A sanitised libblasius needs its runtime first in the program, which these links do not give it.
if(NOT BLASIUS_HAVE_FORTRAN_NAMES OR CMAKE_CROSSCOMPILING OR NOT BLASIUS_SHARED OR NOT BLASIUS_FORTRAN_ADAPTERS
   OR CMAKE_C_FLAGS MATCHES "-fsanitize=")
    return()
endif()

set(_providers baseline openblas mkl)
set(_compilers gfortran flang)
set(_other_tests TRUE) # the drop-in libraries and arpack-ng
if(APPLE)
    set(_providers baseline accelerate)
    set(_other_tests FALSE)
    find_program(_gfortran gfortran NO_CACHE)
    set(_compilers gfortran)
    if(NOT _gfortran)
        set(_compilers "")
    endif()
    if(NOT BLASIUS_BASELINE_LINK STREQUAL "shared")
        return() # both providers' tests link the Shipped baseline directly
    endif()
endif()

find_library(_openblas_lp64 NAMES openblas NO_CACHE)
find_library(_openblas_ilp64 NAMES openblas_64 NO_CACHE)
foreach(_width IN ITEMS LP64 ILP64)
    string(TOLOWER ${_width} _lc)
    if(NOT _openblas_${_lc})
        set(_openblas_${_lc} "")
    endif()
    set(BLASIUS_TEST_OPENBLAS_${_width} "${_openblas_${_lc}}" CACHE FILEPATH
        "An ${_width} OpenBLAS with plain names for the Fortran caller tests")
endforeach()

set(BLASIUS_TEST_ARPACK "" CACHE FILEPATH "The arpack-ng 3.9.1 release archive, for the ARPACK caller tests")

set(_real xlintsts xlintstrfs xeigtsts xdmdeigtsts xlintstd xlintstrfd xlintstds xeigtstd xdmdeigtstd)
set(_complex xlintstc xlintstrfc xeigtstc xdmdeigtstc xlintstz xlintstrfz xlintstzc xeigtstz xdmdeigtstz)

# The options of links.py for one provider and width, in _link; its library in _lib.
macro(_blasius_fortran_link provider width)
    string(TOLOWER ${width} _lc)
    set(_names blasius_fortran)
    if("${width}" STREQUAL "ILP64")
        set(_names blasius_fortran64)
    endif()
    set(_baseline "")
    if(BLASIUS_BASELINE_LINK STREQUAL "shared")
        set(_baseline $<TARGET_FILE_DIR:blasius>/blasius/libblasius_openblas_${_lc}${CMAKE_SHARED_LIBRARY_SUFFIX})
    endif()
    if("${provider}" STREQUAL "baseline")
        set(_lib ${_baseline})
    elseif("${provider}" STREQUAL "accelerate")
        set(_lib "") # known to the script
    elseif("${provider}" STREQUAL "openblas")
        set(_lib ${BLASIUS_TEST_OPENBLAS_${width}})
    else()
        set(_lib ${BLASIUS_TEST_MKL_RT})
    endif()
    set(_link "--objcopy=${CMAKE_OBJCOPY}" --nm ${CMAKE_NM} --width ${_lc} --provider ${provider} "--provider-lib=${_lib}"
        "--baseline-lib=${_baseline}" --cc ${CMAKE_C_COMPILER}
        --signatures ${BLASIUS_GENERATED_DIR}/src/mgr/generated/fortran_signatures.inc
        --blasius $<TARGET_FILE:blasius> --fortran-names $<TARGET_FILE:${_names}>)
endmacro()

function(_blasius_fortran_test name script)
    cmake_parse_arguments(PARSE_ARGV 2 T "" "" "LABELS;ARGS")
    blasius_add_pytest(fortran_names.${name} ${CMAKE_CURRENT_SOURCE_DIR}/${script} ${T_ARGS})
    set_tests_properties(fortran_names.${name} PROPERTIES
        LABELS "fortran_names;${T_LABELS}" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 3600)
endfunction()

set(_ref --ref-lapack ${blasius_ref_lapack_SOURCE_DIR})
foreach(_width IN ITEMS LP64 ILP64)
    foreach(_provider IN LISTS _providers)
        _blasius_fortran_link(${_provider} ${_width})
        _blasius_fortran_test(provider.${_provider}.${_lc} check_provider_names.py
            ARGS ${_link} --work ${CMAKE_CURRENT_BINARY_DIR}/names-${_provider}-${_lc})
        foreach(_fc IN LISTS _compilers)
            set(_case ${_fc}.${_provider}.${_lc})
            _blasius_fortran_test(blas_testing.${_case} check_blas_testing.py
                ARGS --fc ${_fc} ${_link} ${_ref} --work ${CMAKE_CURRENT_BINARY_DIR}/${_fc}-${_provider}-${_lc})
            foreach(_half IN ITEMS real complex)
                list(JOIN _${_half} "," _drivers)
                _blasius_fortran_test(lapack_testing.${_case}.${_half} check_lapack_testing.py LABELS slow
                    ARGS -k same --fc ${_fc} ${_link} ${_ref} --drivers ${_drivers}
                        --programs ${CMAKE_CURRENT_BINARY_DIR}/lapack-${_fc}-${_lc}
                        --work ${CMAKE_CURRENT_BINARY_DIR}/lapack-${_fc}-${_provider}-${_lc}-${_half})
                set_tests_properties(fortran_names.lapack_testing.${_case}.${_half} PROPERTIES
                    FIXTURES_REQUIRED blasius_lapack_programs_${_fc}_${_lc})
            endforeach()
        endforeach()
    endforeach()

    set(_dropin_providers baseline openblas)
    if(NOT _other_tests)
        set(_dropin_providers "")
    endif()
    foreach(_provider IN LISTS _dropin_providers)
        _blasius_fortran_link(${_provider} ${_width})
        list(APPEND _link --dropin $<TARGET_FILE_DIR:blasius_dropin_blas> --fc gfortran)
        set(_case ${_provider}.${_lc})
        blasius_add_pytest(dropin.blas_testing.${_case} ${CMAKE_CURRENT_SOURCE_DIR}/check_blas_testing.py
            ${_link} ${_ref} --work ${CMAKE_CURRENT_BINARY_DIR}/dropin-${_provider}-${_lc})
        set_tests_properties(dropin.blas_testing.${_case} PROPERTIES
            LABELS dropin SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 3600)
        foreach(_half IN ITEMS real complex)
            list(JOIN _${_half} "," _drivers)
            set(_name dropin.lapack_testing.${_case}.${_half})
            blasius_add_pytest(${_name} ${CMAKE_CURRENT_SOURCE_DIR}/check_lapack_testing.py
                -k same ${_link} ${_ref} --drivers ${_drivers} --programs ${CMAKE_CURRENT_BINARY_DIR}/lapack-gfortran-${_lc}
                --work ${CMAKE_CURRENT_BINARY_DIR}/dropin-lapack-${_provider}-${_lc}-${_half})
            set_tests_properties(${_name} PROPERTIES LABELS "dropin;slow" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP"
                TIMEOUT 3600 FIXTURES_REQUIRED blasius_lapack_programs_gfortran_${_lc})
        endforeach()
    endforeach()

    _blasius_fortran_link(baseline ${_width})
    foreach(_fc IN LISTS _compilers)
        _blasius_fortran_test(lapack_programs.${_fc}.${_lc} check_lapack_testing.py LABELS slow
            ARGS -k build --fc ${_fc} --width ${_lc} "--objcopy=${CMAKE_OBJCOPY}"
                --cc ${CMAKE_C_COMPILER} ${_ref} --jobs 2
                --programs ${CMAKE_CURRENT_BINARY_DIR}/lapack-${_fc}-${_lc})
        set_tests_properties(fortran_names.lapack_programs.${_fc}.${_lc} PROPERTIES
            FIXTURES_SETUP blasius_lapack_programs_${_fc}_${_lc} PROCESSORS 2)
        if(NOT _other_tests)
            continue()
        endif()
        _blasius_fortran_test(arpack.${_fc}.${_lc} check_arpack.py LABELS slow
            ARGS --fc ${_fc} ${_link} "--arpack=${BLASIUS_TEST_ARPACK}" --jobs 2
                --work ${CMAKE_CURRENT_BINARY_DIR}/arpack-${_fc}-${_lc})
        set_tests_properties(fortran_names.arpack.${_fc}.${_lc} PROPERTIES PROCESSORS 2)
    endforeach()
endforeach()

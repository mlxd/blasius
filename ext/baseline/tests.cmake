# SPDX-License-Identifier: Apache-2.0
#
# Shipped baseline tests. Included by ext/baseline/CMakeLists.txt after the
# blasius_openblas_<width> targets exist (built or prebuilt). Enabled by
# BLASIUS_TESTS inside BLASius, or BLASIUS_BASELINE_TESTS when standalone.

option(BLASIUS_BASELINE_TESTS "Build the Shipped baseline tests (standalone builds)" OFF)
option(BLASIUS_LAPACK_TESTS
       "Gate the Shipped baseline with the reference LAPACK test suite (label lapack; needs a Fortran compiler as a tool)" OFF)
if(BLASIUS_LAPACK_TESTS)
    enable_testing()
    include(${CMAKE_CURRENT_SOURCE_DIR}/lapack/tests.cmake)
endif()
if(NOT (BLASIUS_TESTS OR BLASIUS_BASELINE_TESTS))
    return()
endif()
enable_testing()

# Exports: only blasius_<width>_* API names in the dynamic symbol table. (An
# embedded baseline has no library of its own: embed.cmake checks at build
# time that its object leaves no baseline symbol global.)
foreach(width IN LISTS _widths)
    if(NOT TARGET blasius_openblas_${width})
        continue()
    endif()
    set(_check_args
        -DNM=${CMAKE_NM}
        -DLIBRARY=$<TARGET_FILE:blasius_openblas_${width}>
        -DPREFIX=blasius_${width}_
        -DFORMAT=${_format})
    if(_symbols_${width})
        list(APPEND _check_args -DSYMBOLS=${_symbols_${width}})
    endif()
    add_test(NAME blasius_baseline_exports_${width}
             COMMAND ${CMAKE_COMMAND} ${_check_args}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exports.cmake)
endforeach()

# Both widths linked into one process, used concurrently. add_test runs it
# through CMAKE_CROSSCOMPILING_EMULATOR (qemu) on cross builds.
if(TARGET blasius_openblas_lp64 AND TARGET blasius_openblas_ilp64)
    find_package(Threads REQUIRED)
    add_executable(blasius_baseline_two_widths ${CMAKE_CURRENT_SOURCE_DIR}/test_two_widths.c)
    target_link_libraries(blasius_baseline_two_widths PRIVATE
        blasius::openblas_lp64 blasius::openblas_ilp64 Threads::Threads)
    if(NOT APPLE)
        target_link_libraries(blasius_baseline_two_widths PRIVATE m)
    endif()
    add_test(NAME blasius_baseline_two_widths COMMAND blasius_baseline_two_widths)

    # ?gemmtr against ?gemmt, which OpenBLAS 0.3.34 needs a correction for
    # (openblas_fixes.cmake). A prebuilt baseline from before it fails here.
    add_executable(blasius_baseline_gemmtr ${CMAKE_CURRENT_SOURCE_DIR}/test_gemmtr.c)
    set_target_properties(blasius_baseline_gemmtr PROPERTIES C_STANDARD 11)
    target_link_libraries(blasius_baseline_gemmtr PRIVATE blasius::openblas_lp64 blasius::openblas_ilp64)
    if(NOT APPLE)
        target_link_libraries(blasius_baseline_gemmtr PRIVATE m)
    endif()
    add_test(NAME blasius_baseline_gemmtr COMMAND blasius_baseline_gemmtr)

    # The pinned build flags, read back from both libraries:
    # MAX_THREADS=64, the threading variant, a threaded dgemm on more than one
    # thread (pthreads, openmp) or no thread at all (serial). Linux only (it
    # counts threads through getrusage and /proc). Runs under qemu on a cross build.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        if(_baseline_threading STREQUAL "serial")
            set(_expect_parallel 0)
        elseif(_baseline_threading STREQUAL "openmp")
            set(_expect_parallel 2)
        else()
            set(_expect_parallel 1)
        endif()
        add_executable(blasius_baseline_build_flags ${CMAKE_CURRENT_SOURCE_DIR}/test_build_flags.c)
        target_link_libraries(blasius_baseline_build_flags PRIVATE
            blasius::openblas_lp64 blasius::openblas_ilp64 m)
        target_compile_definitions(blasius_baseline_build_flags PRIVATE EXPECT_PARALLEL=${_expect_parallel})
        add_test(NAME blasius_baseline_build_flags COMMAND blasius_baseline_build_flags)
        # OpenBLAS is not instrumented, so TSan cannot see how its threads hand over their results. A kernel
        # that calls memset, as the AVX-512 ones do, then looks like a race.
        set_tests_properties(blasius_baseline_build_flags PROPERTIES
            ENVIRONMENT "OPENBLAS_NUM_THREADS=4;OMP_NUM_THREADS=4;TSAN_OPTIONS=halt_on_error=1:ignore_noninstrumented_modules=1")
    endif()
endif()

# x86_64 TARGET floor and DYNAMIC_ARCH core list (check_target_floor.cmake):
# every library keeps a kernel table for each core of openblas_cores.txt, and a
# baseline built here has no AVX, AVX2 or FMA3 in its common code's config.h.
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _test_processor)
if(_format STREQUAL "ELF" AND _test_processor MATCHES "^(x86_64|amd64)$")
    file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/openblas_cores.txt _x86_default_cores REGEX "^x86_64 ")
    string(REGEX REPLACE "^x86_64 " "" _x86_default_cores "${_x86_default_cores}")
    string(REPLACE " " "|" _x86_default_cores "${_x86_default_cores}")
    foreach(width IN LISTS _widths)
        if(NOT TARGET blasius_openblas_${width})
            continue()
        endif()
        set(_floor_args -DLIBRARY=$<TARGET_FILE:blasius_openblas_${width}> -DNM=${CMAKE_NM}
                        "-DCORES=${_x86_default_cores}")
        if(NOT BLASIUS_BASELINE_DIR)
            list(APPEND _floor_args -DCONFIG_H=${CMAKE_CURRENT_BINARY_DIR}/openblas-${width}/config.h)
        endif()
        add_test(NAME blasius_baseline_target_floor_${width}
                 COMMAND ${CMAKE_COMMAND} ${_floor_args}
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/check_target_floor.cmake)
    endforeach()
endif()

# The OpenMP runtime each library links (check_openmp_runtime.cmake): openmp
# carries a DT_NEEDED on the family it recorded (libgomp gnu, libomp llvm),
# pthreads and serial on none.
if(_format STREQUAL "ELF")
    set(_readelf "${CMAKE_READELF}")
    if(NOT _readelf)
        find_program(_readelf NAMES readelf llvm-readelf)
    endif()
    foreach(width IN LISTS _widths)
        if(NOT _readelf OR NOT TARGET blasius_openblas_${width})
            continue()
        endif()
        add_test(NAME blasius_baseline_openmp_runtime_${width}
                 COMMAND ${CMAKE_COMMAND} -DLIBRARY=$<TARGET_FILE:blasius_openblas_${width}>
                         -DREADELF=${_readelf} -DFAMILY=${_baseline_omp}
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/check_openmp_runtime.cmake)
        set_tests_properties(blasius_baseline_openmp_runtime_${width} PROPERTIES LABELS "threading")
    endforeach()
endif()

# The threading option owns USE_OPENMP, USE_THREAD, USE_LOCKING and
# NUM_THREADS: setting one in BLASIUS_OPENBLAS_FLAGS fails the configure, naming
# the option. And an openmp variant without an OpenMP runtime fails with the
# remedy (Apple clang: libomp); CMAKE_DISABLE_FIND_PACKAGE_OpenMP stands in for
# a compiler that has none. Both fail before anything is downloaded.
if(NOT CMAKE_CROSSCOMPILING)
    set(_thr_tests "")
    foreach(_owned IN ITEMS USE_OPENMP USE_THREAD USE_LOCKING NUM_THREADS)
        string(TOLOWER ${_owned} _lc)
        add_test(NAME blasius_baseline_threading_owns_${_lc}
            COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR} "-DGENERATOR=${CMAKE_GENERATOR}"
                    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/threading_checks/${_lc}
                    "-DARGS=-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}|-DBLASIUS_LAPACK_FLAVOUR=C|-DBLASIUS_OPENBLAS_FLAGS=${_owned}=1"
                    -DEXPECT_FAIL=ON
                    "-DEXPECT=BLASIUS_OPENBLAS_FLAGS sets ${_owned}, which BLASIUS_BASELINE_THREADING owns.*-DBLASIUS_BASELINE_THREADING=pthreads[|]openmp[|]serial"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
        list(APPEND _thr_tests blasius_baseline_threading_owns_${_lc})
    endforeach()
    add_test(NAME blasius_baseline_threading_openmp_no_runtime
        COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR} "-DGENERATOR=${CMAKE_GENERATOR}"
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/threading_checks/openmp_no_runtime
                "-DARGS=-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}|-DBLASIUS_LAPACK_FLAVOUR=C|-DBLASIUS_BASELINE_THREADING=openmp|-DCMAKE_DISABLE_FIND_PACKAGE_OpenMP=ON"
                -DEXPECT_FAIL=ON
                "-DEXPECT=BLASIUS_BASELINE_THREADING=openmp links the C compiler's own OpenMP runtime.*install libomp.*-DBLASIUS_BASELINE_THREADING=pthreads or serial"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    list(APPEND _thr_tests blasius_baseline_threading_openmp_no_runtime)
    # A prebuilt baseline is the variant its build record names: asking for
    # another one fails rather than mislabelling it.
    set(_fake_prebuilt ${CMAKE_CURRENT_BINARY_DIR}/threading_checks/prebuilt_serial)
    file(WRITE ${_fake_prebuilt}/baseline-build.json "{ \"threading\" : \"serial\", \"openmp_family\" : \"none\" }\n")
    foreach(_w IN ITEMS lp64 ilp64)
        file(TOUCH ${_fake_prebuilt}/${_lib_prefix}blasius_openblas_${_w}${_lib_suffix})
    endforeach()
    add_test(NAME blasius_baseline_threading_prebuilt_mismatch
        COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR} "-DGENERATOR=${CMAKE_GENERATOR}"
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/threading_checks/prebuilt_mismatch
                "-DARGS=-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}|-DBLASIUS_BASELINE_DIR=${_fake_prebuilt}|-DBLASIUS_BASELINE_THREADING=openmp"
                -DEXPECT_FAIL=ON
                "-DEXPECT=BLASIUS_BASELINE_DIR holds a serial Shipped baseline.*but BLASIUS_BASELINE_THREADING is openmp"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    list(APPEND _thr_tests blasius_baseline_threading_prebuilt_mismatch)
    set_tests_properties(${_thr_tests} PROPERTIES LABELS "threading")
endif()

# Mach-O rename lists on a non-Apple host, when clang and LLVM tools exist.
if(NOT APPLE AND _ob_src)
    find_program(_clang NAMES clang)
    find_program(_llvm_ar NAMES llvm-ar)
    find_program(_llvm_nm NAMES llvm-nm)
    find_program(_llvm_objcopy NAMES llvm-objcopy)
    if(_clang AND _llvm_ar AND _llvm_nm AND _llvm_objcopy)
        add_test(NAME blasius_baseline_macho_lists
                 COMMAND ${CMAKE_COMMAND} -DCLANG=${_clang} -DLLVM_AR=${_llvm_ar}
                         -DLLVM_NM=${_llvm_nm} -DLLVM_OBJCOPY=${_llvm_objcopy}
                         -DOPENBLAS_SOURCE_DIR=${_ob_src}
                         -DRENAME_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/rename.cmake
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/macho_check
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/check_macho.cmake)
    endif()
endif()

# LAPACK flavour and Fortran compiler (fortran.cmake): each check configures
# ext/baseline standalone in a scratch directory. A check whose compiler isn't
# installed reports SKIPPED. ELF hosts only, native builds only.
if(NOT APPLE AND NOT CMAKE_CROSSCOMPILING AND _ob_src)
    set(_fc_checks ${CMAKE_CURRENT_BINARY_DIR}/fortran_checks)
    set(_fc_common -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR} "-DGENERATOR=${CMAKE_GENERATOR}")
    set(_fc_fortran "-DBLASIUS_LAPACK_FLAVOUR=Fortran|-DFETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS=${_ob_src}"
                    "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}")
    string(REPLACE ";" "|" _fc_fortran "${_fc_fortran}")
    # LLVM Flang builds the Fortran flavour; the choice is readable from the
    # cache (and as target properties) by code outside ext/baseline.
    add_test(NAME blasius_baseline_fortran_flang
        COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/flang -DFC=flang
                "-DARGS=${_fc_fortran}|-DBLASIUS_BASELINE_WIDTHS=lp64"
                "-DEXPECT=LAPACK flavour Fortran flang"
                "-DCACHE_EXPECT=^BLASIUS_BASELINE_FORTRAN_COMPILER:INTERNAL=flang$"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    set(_fc_tests blasius_baseline_fortran_flang)
    set(_fc_ob "-DFETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS=${_ob_src}|-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}")
    if(_default_flavour STREQUAL "Fortran" AND _default_fc STREQUAL "flang")
        # The platform default (ADR 0011): no flavour or compiler option gives
        # Fortran LAPACK built with LLVM Flang.
        add_test(NAME blasius_baseline_fortran_default
            COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/default -DNEEDS=flang
                    "-DARGS=${_fc_ob}|-DBLASIUS_BASELINE_WIDTHS=lp64"
                    "-DEXPECT=LAPACK flavour Fortran flang"
                    "-DCACHE_EXPECT=^BLASIUS_BASELINE_LAPACK:INTERNAL=Fortran$|^BLASIUS_BASELINE_FORTRAN_COMPILER:INTERNAL=flang$"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
        # No silent fallback: without Flang the default fails with one message
        # naming the install and both escapes...
        add_test(NAME blasius_baseline_fortran_no_flang
            COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/no_flang -DNO_FLANG_PATH=ON
                    "-DARGS=${_fc_ob}" -DEXPECT_FAIL=ON
                    "-DEXPECT=LLVM Flang [(]flang or flang-new[)] was not found.*install LLVM Flang ${_blasius_flang_floor} or newer.*-DBLASIUS_FORTRAN_COMPILER=gfortran.*-DBLASIUS_LAPACK_FLAVOUR=C"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
        # ...and either escape works without Flang.
        add_test(NAME blasius_baseline_fortran_no_flang_gfortran
            COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/no_flang_gfortran
                    -DNO_FLANG_PATH=ON -DNEEDS=gfortran
                    "-DARGS=${_fc_ob}|-DBLASIUS_FORTRAN_COMPILER=gfortran|-DBLASIUS_BASELINE_WIDTHS=lp64"
                    "-DEXPECT=LAPACK flavour Fortran gfortran"
                    "-DCACHE_EXPECT=^BLASIUS_BASELINE_FORTRAN_COMPILER:INTERNAL=gfortran$"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
        add_test(NAME blasius_baseline_fortran_no_flang_c
            COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/no_flang_c -DNO_FLANG_PATH=ON
                    "-DARGS=${_fc_ob}|-DBLASIUS_LAPACK_FLAVOUR=C|-DBLASIUS_BASELINE_WIDTHS=lp64"
                    "-DEXPECT=LAPACK flavour C"
                    "-DCACHE_EXPECT=^BLASIUS_BASELINE_LAPACK:INTERNAL=C$"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
        list(APPEND _fc_tests blasius_baseline_fortran_default blasius_baseline_fortran_no_flang
             blasius_baseline_fortran_no_flang_gfortran blasius_baseline_fortran_no_flang_c)
    endif()
    # A Flang below the floor (fortran.cmake) is a configure error naming it.
    math(EXPR _below_floor "${_blasius_flang_floor} - 1")
    add_test(NAME blasius_baseline_fortran_flang_floor
        COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/flang_floor -DFC=flang
                "-DFAKE_VERSION=flang version ${_below_floor}.1.0 (blasius test)"
                "-DARGS=${_fc_fortran}|-DBLASIUS_BASELINE_WIDTHS=lp64" -DEXPECT_FAIL=ON
                "-DEXPECT=is LLVM Flang ${_below_floor} .*below the floor of ${_blasius_flang_floor}.*-DBLASIUS_FORTRAN_COMPILER=gfortran.*-DBLASIUS_LAPACK_FLAVOUR=C"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    # A new version of the same Flang at the same path rebuilds the baseline in
    # the same build directory, and the build record follows it.
    add_test(NAME blasius_baseline_fortran_version_change
        COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/version_change -DFC=flang
                "-DFAKE_VERSION=flang version ${_blasius_flang_floor}.1.0 (blasius test A)"
                "-DSECOND_VERSION=flang version ${_blasius_flang_floor}.1.1 (blasius test B)"
                "-DARGS=${_fc_fortran}|-DBLASIUS_BASELINE_WIDTHS=lp64"
                "-DEXPECT=LAPACK flavour Fortran flang"
                "-DSECOND_EXPECT=detecting it again.*the compilers or the OpenBLAS source changed, so OpenBLAS is rebuilt"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    list(APPEND _fc_tests blasius_baseline_fortran_flang_floor blasius_baseline_fortran_version_change)
    # NUM_THREADS is pinned, not the build host's core count:
    # configured on 4 CPUs (taskset), the nested build still compiles
    # MAX_CPU_NUMBER=64. On x86_64 its common code is the NEHALEM floor, with no
    # AVX, AVX2 or FMA3 in config.h on any host.
    find_program(_taskset NAMES taskset)
    set(_on_4_cpus "")
    if(_taskset)
        set(_on_4_cpus ${_taskset} -c 0-3)
    endif()
    set(_num_threads_args "")
    if(_test_processor MATCHES "^(x86_64|amd64)$")
        set(_num_threads_args "-DBUILT_CONFIG_ABSENT=^#define HAVE_(AVX|AVX2|FMA3)$")
    endif()
    add_test(NAME blasius_baseline_num_threads_pinned
        COMMAND ${_on_4_cpus} ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/num_threads
                "-DARGS=${_fc_ob}|-DBLASIUS_LAPACK_FLAVOUR=C|-DBLASIUS_BASELINE_WIDTHS=lp64"
                "-DEXPECT=threading pthreads [(]OpenMP family none[)]"
                -DBUILD_TARGET=blasius_openblas_static_lp64-configure
                -DBUILT_DIR=openblas-lp64 -DBUILT_REGEX=-DMAX_CPU_NUMBER=64 ${_num_threads_args}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    set_tests_properties(blasius_baseline_num_threads_pinned PROPERTIES LABELS "threading")
    # openmp with Fortran LAPACK: GCC's libgomp and Flang's libomp would be
    # two runtimes in one library, so that pairing fails with the remedies.
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        add_test(NAME blasius_baseline_threading_openmp_mixed_runtimes
            COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/openmp_mixed -DFC=flang
                    "-DARGS=${_fc_fortran}|-DBLASIUS_BASELINE_THREADING=openmp" -DEXPECT_FAIL=ON
                    "-DEXPECT=needs one OpenMP runtime for the C and the Fortran code.*gnu family and flang the llvm family.*-DBLASIUS_FORTRAN_COMPILER=gfortran.*-DBLASIUS_LAPACK_FLAVOUR=C"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
        set_tests_properties(blasius_baseline_threading_openmp_mixed_runtimes PROPERTIES
            SKIP_REGULAR_EXPRESSION "SKIPPED: " LABELS "threading;fortran")
    endif()
    # A compiler choice that contradicts the explicit compiler is an error.
    add_test(NAME blasius_baseline_fortran_compiler_conflict
        COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/conflict -DFC=gfortran
                "-DARGS=${_fc_fortran}|-DBLASIUS_FORTRAN_COMPILER=flang" -DEXPECT_FAIL=ON
                "-DEXPECT=BLASIUS_FORTRAN_COMPILER=flang, but the Fortran compiler is .*[(]gfortran[)]"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    # A gfortran not named exactly gfortran still gets the gfortran flags,
    # passed by compiler ID (fortran.cmake): -fdefault-integer-8
    # and -frecursive in the ILP64 nested build, -frecursive and no 64-bit
    # INTEGER in the LP64 one, -DF_INTERFACE_GFORT in the C flags of both.
    set(_fc_name_args ${_fc_common} -DFC=gfortran -DWRAP_NAME=x86_64-blasius-test-gfortran
        "-DEXPECT=LAPACK flavour Fortran gfortran"
        "-DCACHE_EXPECT=^BLASIUS_BASELINE_FORTRAN_COMPILER:INTERNAL=gfortran$")
    add_test(NAME blasius_baseline_fortran_gfortran_name_ilp64
        COMMAND ${CMAKE_COMMAND} ${_fc_name_args} -DWORK_DIR=${_fc_checks}/gfortran_name_ilp64
                "-DARGS=${_fc_fortran}|-DBLASIUS_BASELINE_WIDTHS=ilp64"
                -DBUILD_TARGET=blasius_openblas_static_ilp64-configure
                -DBUILT_DIR=openblas-ilp64
                "-DBUILT_REGEX=-fdefault-integer-8|-frecursive|-DF_INTERFACE_GFORT"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    add_test(NAME blasius_baseline_fortran_gfortran_name_lp64
        COMMAND ${CMAKE_COMMAND} ${_fc_name_args} -DWORK_DIR=${_fc_checks}/gfortran_name_lp64
                "-DARGS=${_fc_fortran}|-DBLASIUS_BASELINE_WIDTHS=lp64"
                -DBUILD_TARGET=blasius_openblas_static_lp64-configure
                -DBUILT_DIR=openblas-lp64
                "-DBUILT_REGEX=-frecursive|-DF_INTERFACE_GFORT"
                "-DBUILT_ABSENT=-fdefault-integer-8"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    # LLVM Flang gets none of the Fortran flags (OpenBLAS keys Flang on its
    # compiler ID, adding -DF_INTERFACE_GFORT itself, and
    # Flang rejects -frecursive).
    add_test(NAME blasius_baseline_fortran_flang_no_gfortran_flags
        COMMAND ${CMAKE_COMMAND} ${_fc_common} -DWORK_DIR=${_fc_checks}/flang_flags -DFC=flang
                "-DARGS=${_fc_fortran}|-DBLASIUS_BASELINE_WIDTHS=ilp64"
                "-DEXPECT=LAPACK flavour Fortran flang"
                -DBUILD_TARGET=blasius_openblas_static_ilp64-configure
                -DBUILT_DIR=openblas-ilp64 "-DBUILT_REGEX=-fdefault-integer-8"
                "-DBUILT_ABSENT=-frecursive|-fno-optimize-sibling-calls|-fno-tree-vectorize"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_configure.cmake)
    set_tests_properties(${_fc_tests}
        blasius_baseline_fortran_compiler_conflict blasius_baseline_fortran_gfortran_name_ilp64
        blasius_baseline_fortran_gfortran_name_lp64 blasius_baseline_fortran_flang_no_gfortran_flags
        PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " LABELS "fortran")
endif()

# Cache script: key changes with the flags, a warm cache is reused unbuilt
# (pytest, cmake/Pytest.cmake).
get_filename_component(_repo_root ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
if(EXISTS ${_repo_root}/tools/ci/test_baseline.py)
    if(NOT COMMAND blasius_add_pytest)
        include(${_repo_root}/cmake/Pytest.cmake)
    endif()
    blasius_add_pytest(blasius_baseline_cache ${_repo_root}/tools/ci/test_baseline.py)
endif()

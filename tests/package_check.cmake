# SPDX-License-Identifier: Apache-2.0
#
# Packaging checks, run by CTest as `cmake -P package_check.cmake` (Linux and macOS).
#
#   -DMODE=shared   install the main build; check layout, SONAME and exports
#                   (only blasius_* names, every dispatch stub strong, none
#                   missing); build and run an out-of-tree consumer, including
#                   a CBLAS call through blasius.h that dispatches to a fixture
#                   provider; find_package of the next minor must fail (SameMinorVersion)
#                   Then, still in this mode: with nothing configured the first
#                   dgemm of each width runs on the Shipped baseline in
#                   <prefix>/lib/blasius (and no system BLAS is loaded), and
#                   the same holds after the install tree is moved.
#   -DMODE=none     BLASIUS_BASELINE_LINK=none: with nothing configured nothing is
#                   probed; the first call logs an Error naming the config options
#                   and aborts
#   -DMODE=parent   a parent's BUILD_SHARED_LIBS=OFF must not make libblasius
#                   static (BLASIUS_SHARED unset)
#   -DMODE=static   BLASIUS_SHARED=OFF: a shared library linking the installed
#                   static target (alone, or with BLASius::compat) exports no
#                   BLASius symbols
#
# The nested builds of the other two modes pass BLASIUS_BASELINE_LINK=none and
# BLASIUS_FORTRAN_ADAPTERS=OFF (the netlib LAPACKE build dominates their time): they
# check packaging, not the Shipped baseline, which would otherwise need a
# BLASIUS_BASELINE_DIR (static) or a from-source OpenBLAS build.
#
# -DNESTED_ADAPTER=ON builds the nested trees with the LAPACKE Adapter on (the shipped
# configuration; the `slow` tests). Mode shared then installs a nested adapter-on tree
# instead of the main build.
#
#   -DSRC_DIR=<source>  -DBUILD_DIR=<main build>  -DWORK_DIR=<scratch>
#   -DTEST_PROVIDER=<fixture provider library>  (mode shared)
#   -DDROPIN_PROGRAM=<a program linked with a libblas.so.3 that is not BLASius's>  (mode shared,
#       where the build has the drop-in libraries)
#   -DGPU=ON  (mode shared: the main build has BLASIUS_GPU, so its install has libblasius_gpu)
#   -DLAPACK_SRC=<Reference-LAPACK source tree: a nested build with the Adapters downloads nothing>
#   -DCC=<C compiler>  -DTHREADS_LIB=<CMAKE_THREAD_LIBS_INIT of the main build>
#       (mode shared: the consumer linked without -pthread)
#   -DCONSUMER_C_FLAGS=<flags>  -DCONSUMER_LINK_FLAGS=<flags>  (optional; the
#       main build's CMAKE_C_FLAGS / CMAKE_EXE_LINKER_FLAGS, for the consumers)
#   -DEXPECT_SONAME=libblasius.so.0.N  -DEXPECT_FULL=libblasius.so.0.N.P
#       (macOS: libblasius.0.N.dylib and libblasius.0.N.P.dylib)
#   -DVERSION=0.N.P  -DVERSION_FULL=<the same, with -dev between releases>
#   -DBASELINE_LINK=<the main build's BLASIUS_BASELINE_LINK> (mode shared): with
#       `embedded` the first calls must load no baseline file at all, and none
#       may be installed (tests/embedded/embedded_check.cmake checks the rest)
cmake_minimum_required(VERSION 3.24)

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
endfunction()

function(expect_fail)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    if(rc EQUAL 0)
        message(FATAL_ERROR "expected failure but succeeded: ${ARGN}")
    endif()
endfunction()

include(${CMAKE_CURRENT_LIST_DIR}/shared_object.cmake)

if(NOT VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.[0-9]+$")
    message(FATAL_ERROR "VERSION is '${VERSION}', not x.y.z")
endif()
set(SERIES "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
math(EXPR NEXT_SERIES "${CMAKE_MATCH_2} + 1")
set(NEXT_SERIES "${CMAKE_MATCH_1}.${NEXT_SERIES}")

function(build_consumer prefix dir version mode)
    set(args -S ${SRC_DIR}/tests/consumer -B ${dir} -DCMAKE_PREFIX_PATH=${prefix}
             -DCONSUMER_VERSION=${version} -DCONSUMER_MODE=${mode}
             -DCONSUMER_TEST_INCLUDE=${SRC_DIR}/tests)
    # Inherit the main build's compile/link flags: a sanitised libblasius needs
    # the sanitizer runtime at the consumer's link step.
    if(CONSUMER_C_FLAGS)
        list(APPEND args "-DCMAKE_C_FLAGS=${CONSUMER_C_FLAGS}")
    endif()
    if(CONSUMER_LINK_FLAGS)
        list(APPEND args "-DCMAKE_EXE_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}"
                         "-DCMAKE_SHARED_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}")
    endif()
    run(${CMAKE_COMMAND} ${args})
    run(${CMAKE_COMMAND} --build ${dir})
endfunction()

if(NESTED_ADAPTER)
    set(nested_adapter_args -DBLASIUS_FORTRAN_ADAPTERS=ON -DBLASIUS_LAPACK_SRC=${LAPACK_SRC})
else()
    set(nested_adapter_args -DBLASIUS_FORTRAN_ADAPTERS=OFF)
endif()

# Configure and build a nested BLASius tree with no Shipped baseline.
# Extra arguments are configure options; TARGET <t> limits what is built.
function(build_nested dir)
    cmake_parse_arguments(PARSE_ARGV 1 N "" "" "TARGET")
    run(${CMAKE_COMMAND} -S ${SRC_DIR} -B ${dir} -G Ninja ${N_UNPARSED_ARGUMENTS}
        -DBLASIUS_BASELINE_LINK=none ${nested_adapter_args})
    if(N_TARGET)
        run(${CMAKE_COMMAND} --build ${dir} --target ${N_TARGET})
    else()
        run(${CMAKE_COMMAND} --build ${dir})
    endif()
endfunction()

# Runs a first-call consumer with no BLASius configuration in the environment,
# and the library directory on the loader path. Sets RUN_OUTPUT, RUN_ERROR, RUN_RC.
function(run_unconfigured exe libdir)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env
                            --unset=BLASIUS_BLAS_LIB --unset=BLASIUS_BLAS_PREFIX --unset=BLASIUS_BLAS_SUFFIX
                            --unset=BLASIUS_INDEX_WIDTH --unset=BLASIUS_CONFIG --unset=BLASIUS_LOG
                            "${SO_PATH_VARIABLE}=${libdir}" ${exe}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    set(RUN_RC "${rc}" PARENT_SCOPE)
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
    set(RUN_ERROR "${err}" PARENT_SCOPE)
endfunction()

# The BLAS modules a first-call consumer reports must be exactly the Shipped
# baseline's two files under `dir`; with an embedded baseline, none.
function(check_only_shipped_baseline output dir)
    if(BASELINE_LINK STREQUAL "embedded")
        file(GLOB files LIST_DIRECTORIES FALSE ${dir}/*)
        if(output MATCHES "module ([^\n]+)" OR files)
            message(FATAL_ERROR "an embedded baseline must load and install no baseline file:\n${output}")
        endif()
        return()
    endif()
    string(REGEX MATCHALL "module [^\n]+" modules "${output}")
    set(lp64 FALSE)
    set(ilp64 FALSE)
    foreach(m IN LISTS modules)
        string(REGEX REPLACE "^module " "" path "${m}")
        if(path STREQUAL "${dir}/libblasius_openblas_lp64${SO_SUFFIX}")
            set(lp64 TRUE)
        elseif(path STREQUAL "${dir}/libblasius_openblas_ilp64${SO_SUFFIX}")
            set(ilp64 TRUE)
        else()
            message(FATAL_ERROR "a BLAS module other than the Shipped baseline in ${dir} was loaded: ${path}\n${output}")
        endif()
    endforeach()
    if(NOT lp64 OR NOT ilp64)
        message(FATAL_ERROR "the Shipped baseline of both widths should be loaded from ${dir}:\n${output}")
    endif()
endfunction()

file(REMOVE_RECURSE ${WORK_DIR})
file(MAKE_DIRECTORY ${WORK_DIR})

set(FORTRAN_ARCHIVES blasius_fortran blasius_fortran64)
set(DROPIN_LIBRARIES blasius_dropin)
if(APPLE) # the drop-in libraries are for ELF only
    set(DROPIN_LIBRARIES "")
endif()

if(MODE STREQUAL "shared")
    set(prefix ${WORK_DIR}/prefix)
    if(NESTED_ADAPTER)
        build_nested(${WORK_DIR}/build)
        set(BUILD_DIR ${WORK_DIR}/build)
    endif()
    run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${prefix})
    # Layout: real file plus the SONAME and linker-name symlinks.
    foreach(f IN ITEMS ${EXPECT_FULL} ${EXPECT_SONAME} libblasius${SO_SUFFIX})
        if(NOT EXISTS ${prefix}/lib/${f})
            message(FATAL_ERROR "missing ${prefix}/lib/${f}")
        endif()
    endforeach()
    if(IS_SYMLINK ${prefix}/lib/${EXPECT_FULL})
        message(FATAL_ERROR "${EXPECT_FULL} must be the real file")
    endif()
    foreach(f IN ITEMS ${EXPECT_SONAME} libblasius${SO_SUFFIX} libblasius_override${SO_SUFFIX})
        if(NOT IS_SYMLINK ${prefix}/lib/${f})
            message(FATAL_ERROR "${f} must be a symlink")
        endif()
    endforeach()
    # The linker-name symlinks are development files: a
    # Runtime-only install has neither, a Development-only install has both.
    run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${WORK_DIR}/prefix-runtime --component BLASius_Runtime)
    run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${WORK_DIR}/prefix-dev --component BLASius_Development)
    foreach(f IN ITEMS libblasius${SO_SUFFIX} libblasius_override${SO_SUFFIX})
        if(EXISTS ${WORK_DIR}/prefix-runtime/lib/${f} OR IS_SYMLINK ${WORK_DIR}/prefix-runtime/lib/${f})
            message(FATAL_ERROR "the BLASius_Runtime component installs ${f}; it belongs to BLASius_Development")
        endif()
        if(NOT IS_SYMLINK ${WORK_DIR}/prefix-dev/lib/${f})
            message(FATAL_ERROR "the BLASius_Development component must install the ${f} symlink")
        endif()
    endforeach()
    # The drop-in libraries with a distribution's names: real files, a runtime part, in their own
    # directory only.
    file(GLOB_RECURSE dropin RELATIVE ${WORK_DIR}/prefix-runtime ${WORK_DIR}/prefix-runtime/*.so.3)
    list(SORT dropin)
    set(want "")
    if(DROPIN_PROGRAM)
        foreach(part IN ITEMS blas cblas lapack lapacke)
            foreach(family IN ITEMS "" 64 64_)
                list(APPEND want lib/blasius/dropin/lib${part}${family}.so.3)
            endforeach()
        endforeach()
    endif()
    list(SORT want)
    if(NOT dropin STREQUAL want)
        message(FATAL_ERROR "the drop-in libraries must be ${want}, got: ${dropin}")
    endif()
    # The public C headers, the C++ definitions they are generated from (abi/,
    # which they include under C++) and the header-only C++
    # wrapper (blasius.hpp, its blasius_expected.hpp and generated overload
    # table) are installed; no internal C++ header is.
    file(GLOB_RECURSE cxx_headers RELATIVE ${prefix}/include ${prefix}/include/*.hpp)
    list(SORT cxx_headers)
    # libblasius_gpu is opt-in: its library and both headers are there with BLASIUS_GPU, and else nothing is.
    set(_abi "c_enumerator;config;lapack_info;provider_spec;runtime;sparse;status;types;width")
    file(GLOB gpu_files RELATIVE ${prefix} ${prefix}/lib/*gpu* ${prefix}/include/blasius/*gpu*)
    if(GPU AND NOT NESTED_ADAPTER) # a nested tree has the option's default, OFF
        list(INSERT _abi 2 gpu)
        string(REPLACE "libblasius" "libblasius_gpu" _gpu_full ${EXPECT_FULL})
        string(REPLACE "libblasius" "libblasius_gpu" _gpu_soname ${EXPECT_SONAME})
        set(_gpu_want include/blasius/blasius_gpu.h lib/libblasius_gpu${SO_SUFFIX} lib/${_gpu_soname} lib/${_gpu_full})
        so_soname(${prefix}/lib/${_gpu_full} soname)
        if(NOT soname STREQUAL _gpu_soname)
            message(FATAL_ERROR "wrong SONAME: ${soname}, expected ${_gpu_soname}")
        endif()
    else()
        set(_gpu_want "")
    endif()
    if(NOT gpu_files STREQUAL _gpu_want)
        message(FATAL_ERROR "the installed GPU library must be '${_gpu_want}', got '${gpu_files}'")
    endif()
    list(TRANSFORM _abi PREPEND "blasius/abi/")
    list(TRANSFORM _abi APPEND ".hpp")
    list(APPEND _abi blasius/blasius.hpp blasius/blasius_expected.hpp)
    if(NOT cxx_headers STREQUAL _abi)
        message(FATAL_ERROR "the installed C++ headers must be exactly the wrapper's, got: ${cxx_headers}")
    endif()
    if(NOT EXISTS ${prefix}/include/blasius/blasius_int64_overloads.inc)
        message(FATAL_ERROR "missing ${prefix}/include/blasius/blasius_int64_overloads.inc")
    endif()
    # SONAME.
    so_soname(${prefix}/lib/${EXPECT_FULL} soname)
    if(NOT soname STREQUAL EXPECT_SONAME)
        message(FATAL_ERROR "wrong SONAME: ${soname}, expected ${EXPECT_SONAME}")
    endif()
    so_needed(${prefix}/lib/${EXPECT_FULL} needed)
    if(THREADS_LIB AND NOT needed MATCHES "libpthread\\.so")
        message(FATAL_ERROR "libblasius must need libpthread itself on this C library: ${needed}")
    endif()
    # Exports: only prefixed names (ADR 0002). No unprefixed CBLAS/LAPACKE
    # name, and every dispatch stub present, strong, in both widths.
    so_exports(${prefix}/lib/${EXPECT_FULL} names)
    list(LENGTH names n)
    if(n EQUAL 0)
        message(FATAL_ERROR "no exports at all")
    endif()
    foreach(name IN LISTS names)
        if(NOT name MATCHES "^blasius_")
            message(FATAL_ERROR "unintended export: ${name}")
        endif()
    endforeach()
    set(expected_stubs 0)
    foreach(table IN ITEMS cblas_functions.inc lapacke_functions.inc)
        file(STRINGS ${BUILD_DIR}/generated/include/blasius/${table} entries REGEX "^BL_FN\\(")
        list(LENGTH entries count)
        math(EXPR expected_stubs "${expected_stubs} + 2 * ${count}")
    endforeach()
    set(stubs ${names})
    list(FILTER stubs INCLUDE REGEX "^blasius_(cblas|LAPACKE)_")
    list(LENGTH stubs found_stubs)
    if(NOT found_stubs EQUAL expected_stubs)
        message(FATAL_ERROR "expected ${expected_stubs} prefixed stubs, found ${found_stubs}")
    endif()
    foreach(sym IN ITEMS blasius_cblas_dgemm blasius_cblas_dgemm_64 blasius_LAPACKE_dgesv blasius_LAPACKE_dgesv_64)
        if(NOT sym IN_LIST names)
            message(FATAL_ERROR "missing stub ${sym}")
        endif()
    endforeach()
    so_weak_exports(${prefix}/lib/${EXPECT_FULL} weak)
    list(FILTER weak INCLUDE REGEX "^blasius_(cblas|LAPACKE)_")
    if(weak)
        message(FATAL_ERROR "a dispatch stub is weak; they must be strong: ${weak}")
    endif()
    # Out-of-tree consumer.
    build_consumer(${prefix} ${WORK_DIR}/consumer ${SERIES} exe)
    run(${WORK_DIR}/consumer/consumer)
    # BLASius::gpu, and only where it was installed.
    if(GPU AND NOT NESTED_ADAPTER)
        run(${WORK_DIR}/consumer/consumer_gpu)
    elseif(EXISTS ${WORK_DIR}/consumer/consumer_gpu)
        message(FATAL_ERROR "the package has a BLASius::gpu that was not built")
    endif()
    # The default header binds source-level cblas_ddot to the prefixed symbol:
    # the object references no unprefixed name, and the call dispatches.
    so_undefined(${WORK_DIR}/consumer/consumer_dot undefined)
    if(NOT "blasius_cblas_ddot" IN_LIST undefined)
        message(FATAL_ERROR "consumer_dot does not reference blasius_cblas_ddot: ${undefined}")
    endif()
    if("cblas_ddot" IN_LIST undefined)
        message(FATAL_ERROR "consumer_dot references an unprefixed name: ${undefined}")
    endif()
    run(${CMAKE_COMMAND} -E env BLASIUS_BLAS_LIB=${TEST_PROVIDER} BLASIUS_BLAS_PREFIX=scipy_
        ${WORK_DIR}/consumer/consumer_dot)
    # SameMinorVersion: the next minor must be rejected, this version accepted. A development build
    # counts as the version it leads to.
    expect_fail(${CMAKE_COMMAND} -S ${SRC_DIR}/tests/consumer -B ${WORK_DIR}/consumer02
                -DCMAKE_PREFIX_PATH=${prefix} -DCONSUMER_VERSION=${NEXT_SERIES})
    run(${CMAKE_COMMAND} -S ${SRC_DIR}/tests/consumer -B ${WORK_DIR}/consumer010
        -DCMAKE_PREFIX_PATH=${prefix} -DCONSUMER_VERSION=${VERSION})

    # Default search is the Shipped baseline, found through dladdr on libblasius.
    # With nothing configured, the first call of each width runs on it, and no
    # system BLAS (this machine's, if any) is loaded. (A nested tree has no
    # Shipped baseline, so only the main build's install is checked.)
    if(NOT NESTED_ADAPTER)
        run_unconfigured(${WORK_DIR}/consumer/consumer_first_call ${prefix}/lib)
        if(NOT RUN_RC EQUAL 0)
            message(FATAL_ERROR "first call failed (${RUN_RC}):\n${RUN_OUTPUT}\n${RUN_ERROR}")
        endif()
        check_only_shipped_baseline("${RUN_OUTPUT}" ${prefix}/lib/blasius)
        # The same C program compiled by hand, naming only -lblasius: libblasius
        # brings its own threads dependency, so no -pthread is needed. Before
        # glibc 2.34 the pthread functions are in libpthread.so.0, and without
        # that dependency the first call aborts with std::system_error. From
        # glibc 2.34 on they are in libc.so.6 and this passes either way.
        separate_arguments(c_flags UNIX_COMMAND "${CONSUMER_C_FLAGS}")
        separate_arguments(link_flags UNIX_COMMAND "${CONSUMER_LINK_FLAGS}")
        run(${CC} ${c_flags} -I${prefix}/include -I${SRC_DIR}/tests ${SRC_DIR}/tests/consumer/first_call.c
            -o ${WORK_DIR}/first_call_no_pthread ${link_flags} -L${prefix}/lib -lblasius)
        run_unconfigured(${WORK_DIR}/first_call_no_pthread ${prefix}/lib)
        if(NOT RUN_RC EQUAL 0)
            message(FATAL_ERROR "a C consumer linked without -pthread failed (${RUN_RC}):\n${RUN_OUTPUT}\n${RUN_ERROR}")
        endif()
        # A program linked with another libblas.so.3, given only the directory of the drop-in
        # libraries: they find libblasius above it, and that the Shipped baseline.
        if(DROPIN_PROGRAM)
            run_unconfigured(${DROPIN_PROGRAM} ${prefix}/lib/blasius/dropin)
            if(NOT RUN_RC EQUAL 0 OR NOT RUN_OUTPUT STREQUAL "ddot 32\n")
                message(FATAL_ERROR "a program was not served by the installed drop-in libraries (${RUN_RC}):\n${RUN_OUTPUT}\n${RUN_ERROR}")
            endif()
        endif()
        # Relocatable: moving the whole install tree changes nothing.
        file(RENAME ${prefix} ${WORK_DIR}/moved)
        run_unconfigured(${WORK_DIR}/consumer/consumer_first_call ${WORK_DIR}/moved/lib)
        if(NOT RUN_RC EQUAL 0)
            message(FATAL_ERROR "first call after moving the install tree failed (${RUN_RC}):\n${RUN_OUTPUT}\n${RUN_ERROR}")
        endif()
        check_only_shipped_baseline("${RUN_OUTPUT}" ${WORK_DIR}/moved/lib/blasius)
    endif()

elseif(MODE STREQUAL "none")
    set(prefix ${WORK_DIR}/prefix)
    # The compat archives, override library and the blasius command are installed too, so they are built.
    build_nested(${WORK_DIR}/build TARGET blasius blasius_compat blasius_compat64 ${FORTRAN_ARCHIVES}
                 blasius_override ${DROPIN_LIBRARIES} blasius_command)
    run(${CMAKE_COMMAND} --install ${WORK_DIR}/build --prefix ${prefix})
    file(GLOB baseline_files LIST_DIRECTORIES FALSE ${prefix}/lib/blasius/*)
    if(baseline_files)
        message(FATAL_ERROR "a none build must not install baseline files: ${baseline_files}")
    endif()
    # This tree has every option's default, so no part of the GPU library.
    file(GLOB_RECURSE gpu_files ${prefix}/*gpu*)
    if(gpu_files)
        message(FATAL_ERROR "the GPU library is opt-in, but a default build installs ${gpu_files}")
    endif()
    build_consumer(${prefix} ${WORK_DIR}/consumer ${SERIES} exe)
    # With a system BLAS on the machine and nothing configured: no probing, an
    # Error naming the config options, then an abort on the first call.
    run_unconfigured(${WORK_DIR}/consumer/consumer_first_call ${prefix}/lib)
    # `cmake -E env` reports a signalled child as exit 1 plus "Subprocess aborted".
    if(RUN_RC EQUAL 0 OR NOT RUN_ERROR MATCHES "Subprocess aborted")
        message(FATAL_ERROR "the first call should abort, got '${RUN_RC}':\n${RUN_OUTPUT}\n${RUN_ERROR}")
    endif()
    foreach(needle IN ITEMS "blasius[error]" "no Shipped baseline" "BLASIUS_DENSE_LP64_PROVIDER" "BLASIUS_BASELINE_LINK=none")
        string(FIND "${RUN_ERROR}" "${needle}" at)
        if(at EQUAL -1)
            message(FATAL_ERROR "the Error message lacks '${needle}':\n${RUN_ERROR}")
        endif()
    endforeach()
    if(RUN_OUTPUT MATCHES "module ")
        message(FATAL_ERROR "a BLAS library was loaded without being named:\n${RUN_OUTPUT}")
    endif()

elseif(MODE STREQUAL "parent")
    run(${CMAKE_COMMAND} -S ${SRC_DIR} -B ${WORK_DIR}/build -G Ninja -DBUILD_SHARED_LIBS=OFF
        -DBLASIUS_BASELINE_LINK=none -DBLASIUS_FORTRAN_ADAPTERS=OFF)
    run(${CMAKE_COMMAND} --build ${WORK_DIR}/build --target blasius)
    if(NOT EXISTS ${WORK_DIR}/build/${EXPECT_FULL} OR EXISTS ${WORK_DIR}/build/libblasius.a)
        message(FATAL_ERROR "BUILD_SHARED_LIBS=OFF from a parent changed libblasius")
    endif()
    so_soname(${WORK_DIR}/build/${EXPECT_FULL} soname)
    if(NOT soname STREQUAL EXPECT_SONAME)
        message(FATAL_ERROR "not a shared library with the expected SONAME: ${soname}")
    endif()

elseif(MODE STREQUAL "static")
    set(prefix ${WORK_DIR}/prefix)
    # The compat archives and the blasius command are installed too, so they are built.
    build_nested(${WORK_DIR}/build -DBLASIUS_SHARED=OFF TARGET blasius blasius_compat blasius_compat64
                 ${FORTRAN_ARCHIVES} blasius_command)
    run(${CMAKE_COMMAND} --install ${WORK_DIR}/build --prefix ${prefix})
    build_consumer(${prefix} ${WORK_DIR}/consumer ${SERIES} sharedlib)
    file(GLOB_RECURSE consumer_lib ${WORK_DIR}/consumer/libconsumer_lib${SO_SUFFIX})
    so_exports(${consumer_lib} names)
    if(NOT "consumer_version" IN_LIST names)
        message(FATAL_ERROR "the consumer's own export is missing: ${names}")
    endif()
    foreach(name IN LISTS names)
        if(name MATCHES "^(blasius_|cblas_|LAPACKE_)")
            message(FATAL_ERROR "static BLASius symbol re-exported: ${name}")
        endif()
    endforeach()
    # Standard names through compat: settled in the library, none exported or
    # left undefined, still no BLASius symbol out.
    file(GLOB_RECURSE compat_lib ${WORK_DIR}/consumer/libconsumer_compat_lib${SO_SUFFIX})
    so_exports(${compat_lib} names)
    if(NOT "consumer_ddot" IN_LIST names)
        message(FATAL_ERROR "the compat consumer's own export is missing: ${names}")
    endif()
    foreach(name IN LISTS names)
        if(name MATCHES "^(blasius_|cblas_|LAPACKE_)")
            message(FATAL_ERROR "compat consumer re-exports ${name}")
        endif()
    endforeach()
    so_undefined(${compat_lib} undefined)
    list(FILTER undefined INCLUDE REGEX "^(cblas_|LAPACKE_|blasius_)")
    if(undefined)
        message(FATAL_ERROR "the compat consumer left a standard or BLASius name undefined: ${undefined}")
    endif()

else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()

message(STATUS "package_check ${MODE}: ok")

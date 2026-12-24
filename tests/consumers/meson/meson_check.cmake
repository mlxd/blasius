# SPDX-License-Identifier: Apache-2.0
#
# meson and pkg-config Consumers of an installed BLASius. Run by CTest as
# `cmake -P meson_check.cmake` (tests/consumers/meson/CMakeLists.txt). The
# projects under prefixed/ and compat/ see only the staged install, found
# through PKG_CONFIG_PATH.
#
#   -DMODE=install    stage `cmake --install` of the main build into
#                     <WORK_DIR>/stage (the fixture) and check every .pc file:
#                     pkg-config --validate, the flags, no absolute path
#   -DMODE=installed  prefixed/ with meson (dependency('blasius')) and the same
#                     source with `cc $(pkg-config --cflags --libs blasius)`
#   -DMODE=compat     compat/ with meson (dependency('blasius-compat')), and
#                     with cc and pkg-config for blasius-compat,
#                     blasius-compat64, blasius-fortran, blasius-fortran64 and
#                     (shared only) blasius-override
#
# installed and compat build and run against a copy of the stage, then move
# that copy and build and run again: the .pc files are relocatable.
#
#   -DSRC_DIR=<source>  -DBUILD_DIR=<main build>  -DWORK_DIR=<scratch>
#   -DVENV=<tooling venv; meson and ninja come from its bin/>
#   -DPKG_CONFIG=<pkg-config or pkgconf>  -DCC=<C compiler>
#   -DSHARED=<ON|OFF: BLASIUS_SHARED of the main build>
#   -DWIDTHS=<lp64|ilp64|both: BLASIUS_BASELINE_WIDTHS; a program of a width
#       the Shipped baseline lacks is built but not run>
#   -DCONSUMER_C_FLAGS / -DCONSUMER_LINK_FLAGS (optional; the main build's
#       flags, so a sanitised libblasius links)
#
# Exits 77 (CTest: Skipped) when meson is missing from the venv or there is no
# pkg-config.
cmake_minimum_required(VERSION 3.24)

function(skip why)
    message("BLASIUS_SKIP: ${why}")
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
        cmake_language(EXIT 77)
    endif()
    # Older CMake: the caller returns, and CTest's SKIP_REGULAR_EXPRESSION matches the line above.
endfunction()

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
    set(RUN_ERROR "${err}" PARENT_SCOPE)
endfunction()

function(expect_match text regex what)
    if(NOT text MATCHES "${regex}")
        message(FATAL_ERROR "${what}: expected /${regex}/ in:\n${text}")
    endif()
endfunction()

function(expect_no_match text regex what)
    if(text MATCHES "${regex}")
        message(FATAL_ERROR "${what}: did not expect /${regex}/ (matched '${CMAKE_MATCH_0}') in:\n${text}")
    endif()
endfunction()

if(NOT PKG_CONFIG OR NOT EXISTS "${PKG_CONFIG}")
    skip("no pkg-config (install pkgconf)")
    return()
endif()

set(STAGE ${WORK_DIR}/stage)
set(PC_NAMES blasius blasius-compat blasius-compat64 blasius-fortran blasius-fortran64)
if(SHARED)
    list(APPEND PC_NAMES blasius-override)
    set(STATIC_ARG "")
else()
    set(STATIC_ARG --static)
endif()

include(${CMAKE_CURRENT_LIST_DIR}/../../shared_object.cmake)

# Nothing from the caller's environment reaches the build or the run.
set(CLEAN_ENV ${CMAKE_COMMAND} -E env --unset=LD_LIBRARY_PATH --unset=LD_PRELOAD --unset=BLASIUS_CONFIG
              --unset=BLASIUS_BLAS_LIB --unset=BLASIUS_LAPACK_LIB --unset=PKG_CONFIG_LIBDIR
              --unset=PKG_CONFIG_SYSROOT_DIR OPENBLAS_NUM_THREADS=1)

# pkg-config <args> against the .pc files under <prefix>; sets PC_FLAGS (a list).
function(pkg_config prefix)
    run(${CLEAN_ENV} PKG_CONFIG_PATH=${prefix}/lib/pkgconfig ${PKG_CONFIG} ${ARGN})
    string(STRIP "${RUN_OUTPUT}" out)
    separate_arguments(flags UNIX_COMMAND "${out}")
    set(PC_FLAGS "${flags}" PARENT_SCOPE)
endfunction()

# Run a Consumer program of index width <width> (lp64 or ilp64): it must print `ok` and
# leave no UBSan report.
function(run_consumer exe width)
    if(WIDTHS AND NOT WIDTHS STREQUAL "both" AND NOT WIDTHS STREQUAL width)
        message(STATUS "${exe}: built; not run, the Shipped baseline has no ${width} width")
        return()
    endif()
    run(${CLEAN_ENV} ${exe})
    expect_match("${RUN_OUTPUT}" " ok" "${exe}")
    if("${RUN_ERROR}" MATCHES "runtime error:[^\n]*")
        message(FATAL_ERROR "UBSan report from ${exe}: ${CMAKE_MATCH_0}\n${RUN_ERROR}")
    endif()
    message(STATUS "${exe}: ${RUN_OUTPUT}")
endfunction()

# meson setup, compile and run <project> against <prefix>, in <bdir>.
function(meson_build_run project prefix bdir exe)
    set(env ${CLEAN_ENV} PKG_CONFIG_PATH=${prefix}/lib/pkgconfig PKG_CONFIG=${PKG_CONFIG} CC=${CC}
            "CFLAGS=${CONSUMER_C_FLAGS}" "LDFLAGS=${CONSUMER_LINK_FLAGS}")
    if(NINJA)
        list(APPEND env NINJA=${NINJA})
    endif()
    set(options "")
    if(NOT SHARED)
        list(APPEND options -Dprefer_static=true)
    endif()
    file(REMOVE_RECURSE ${bdir})
    run(${env} ${MESON} setup ${bdir} ${SRC_DIR}/tests/consumers/meson/${project} ${options})
    run(${env} ${MESON} compile -C ${bdir})
    run_consumer(${bdir}/${exe} lp64)
    set(BUILT ${bdir}/${exe} PARENT_SCOPE)
endfunction()

# Compile <source> with cc and the flags `pkg-config --cflags --libs <name>` gives (plus
# --static for a static libblasius), the plain-Makefile route; run it as a <width> program.
# Further arguments are compile flags.
function(cc_build_run name source prefix exe width)
    pkg_config(${prefix} --cflags --libs ${STATIC_ARG} ${name})
    set(pc ${PC_FLAGS})
    pkg_config(${prefix} --variable=libdir ${name})
    set(libdir ${PC_FLAGS})
    separate_arguments(cflags UNIX_COMMAND "${CONSUMER_C_FLAGS}")
    separate_arguments(ldflags UNIX_COMMAND "${CONSUMER_LINK_FLAGS}")
    get_filename_component(dir ${exe} DIRECTORY)
    file(MAKE_DIRECTORY ${dir})
    run(${CLEAN_ENV} ${CC} ${cflags} ${ARGN} ${source} ${pc} -Wl,-rpath,${libdir} ${ldflags} -o ${exe})
    run_consumer(${exe} ${width})
endfunction()

# Copy the stage to <WORK_DIR>/<mode>/prefix-a, build and run there with <fn>, move
# the copy to prefix-b and do it again.
macro(at_two_places fn)
    set(_root ${WORK_DIR}/${MODE})
    file(REMOVE_RECURSE ${_root})
    file(MAKE_DIRECTORY ${_root})
    file(COPY ${STAGE} DESTINATION ${_root})
    file(RENAME ${_root}/stage ${_root}/prefix-a)
    cmake_language(CALL ${fn} ${_root}/prefix-a ${_root}/a)
    file(RENAME ${_root}/prefix-a ${_root}/prefix-b)
    cmake_language(CALL ${fn} ${_root}/prefix-b ${_root}/b)
endmacro()

if(MODE STREQUAL "install")
    file(REMOVE_RECURSE ${STAGE})
    run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${STAGE})
    foreach(name IN LISTS PC_NAMES)
        set(pc ${STAGE}/lib/pkgconfig/${name}.pc)
        if(NOT EXISTS ${pc})
            message(FATAL_ERROR "the install has no ${pc}")
        endif()
        file(READ ${pc} text)
        # Relocatable: every path in the file comes from ${pcfiledir}.
        expect_no_match("${text}" "${STAGE}" "${name}.pc names the install prefix")
        expect_match("${text}" "prefix=\\\${pcfiledir}/" "${name}.pc prefix")
        run(${CLEAN_ENV} PKG_CONFIG_PATH=${STAGE}/lib/pkgconfig ${PKG_CONFIG} --validate ${name})
        pkg_config(${STAGE} --cflags --libs ${STATIC_ARG} ${name})
        list(JOIN PC_FLAGS " " flags)
        string(JOIN " " what pkg-config --cflags --libs ${STATIC_ARG} ${name})
        message(STATUS "${what}: ${flags}")
        expect_match("${flags}" "-I[^ ]*/include( |$)" "${name} Cflags")
        expect_match("${flags}" "-lblasius( |$)" "${name} Libs")
        if(NOT name STREQUAL "blasius")
            string(REPLACE "-" "_" lib "${name}")
            expect_match("${flags}" "-l${lib} .*-lblasius( |$)" "${name} Libs: its library before libblasius")
        endif()
        if(NOT SHARED)
            expect_match("${flags}" "-DBLASIUS_STATIC" "${name} Cflags of a static libblasius")
        endif()
    endforeach()
    if(NOT SHARED AND EXISTS ${STAGE}/lib/pkgconfig/blasius-override.pc)
        message(FATAL_ERROR "a static libblasius has no override library, but blasius-override.pc is installed")
    endif()
    message(STATUS "installed into ${STAGE}")
    return()
endif()

# installed and compat need meson.
set(MESON ${VENV}/bin/meson)
if(NOT EXISTS ${MESON} AND DEFINED ENV{BLASIUS_VENV})
    set(VENV $ENV{BLASIUS_VENV})
    set(MESON ${VENV}/bin/meson)
endif()
if(NOT EXISTS ${MESON})
    skip("meson not found at ${MESON}; install the pinned tooling with /usr/bin/python3 tools/ci/bootstrap.py, "
         "or point BLASIUS_VENV at a venv that has it")
    return()
endif()
set(NINJA "")
if(EXISTS ${VENV}/bin/ninja)
    set(NINJA ${VENV}/bin/ninja)
endif()

if(MODE STREQUAL "installed")
    function(installed_at prefix dir)
        meson_build_run(prefixed ${prefix} ${dir}/meson prefixed)
        if(SHARED)
            # The prefixed name, from libblasius at load time.
            so_undefined(${BUILT} names)
            expect_match("${names}" "blasius_cblas_dgemm" "the meson program references the prefixed name")
        endif()
        cc_build_run(blasius ${SRC_DIR}/tests/consumers/meson/prefixed/main.c ${prefix} ${dir}/cc/prefixed lp64)
    endfunction()
    at_two_places(installed_at)

elseif(MODE STREQUAL "compat")
    function(compat_at prefix dir)
        set(src ${SRC_DIR}/tests/consumers/meson/compat/main.c)
        meson_build_run(compat ${prefix} ${dir}/meson compat)
        if(SHARED)
            # compat settled cblas_ddot in the program; the call leaves through the prefixed name.
            so_undefined(${BUILT} names)
            expect_match("${names}" "blasius_cblas_ddot" "the compat program references the prefixed name")
            expect_no_match(";${names};" ";cblas_ddot;" "the compat program leaves cblas_ddot to the loader")
        endif()
        cc_build_run(blasius-compat ${src} ${prefix} ${dir}/cc/compat lp64)
        cc_build_run(blasius-compat64 ${src} ${prefix} ${dir}/cc/compat64 ilp64 -DCOMPAT_ILP64)
        set(src_fortran ${SRC_DIR}/tests/consumers/meson/compat/fortran.c)
        cc_build_run(blasius-fortran ${src_fortran} ${prefix} ${dir}/cc/fortran lp64)
        cc_build_run(blasius-fortran64 ${src_fortran} ${prefix} ${dir}/cc/fortran64 ilp64 -DCOMPAT_ILP64)
        if(SHARED)
            cc_build_run(blasius-override ${src} ${prefix} ${dir}/cc/override lp64)
        endif()
    endfunction()
    at_two_places(compat_at)

elseif(MODE STREQUAL "subproject")
    # -DMODE=subproject: BLASius from source through meson (docs/CONSUMING.md, "Build from source
    # in meson"). A copy of the parent project under subproject/ asks for dependency('blasius')
    # with a fallback to subprojects/blasius.wrap. The subproject directory is already in place
    # (a link to this source tree), and --wrap-mode=nodownload keeps meson from fetching.
    #   1. With the stage (the fixture) on PKG_CONFIG_PATH, the parent takes that installed copy
    #      and never runs the subproject.
    #   2. With nothing on PKG_CONFIG_PATH, it builds BLASius through the root meson.build,
    #      which drives CMake with the Shipped baseline this build staged (-DBASELINE_DIR), so
    #      nothing is downloaded or built from OpenBLAS source. It runs the programs from the
    #      build directory, runs `meson install`, moves the prefix and the build directory, and
    #      runs the installed programs from the moved prefix.
    # Inputs beyond the header's: -DCXX, -DCONSUMER_CXX_FLAGS, -DBASELINE_DIR, -DJOBS (the
    # parallel level of the CMake build inside meson). Both builds take the main build's
    # flags through CFLAGS, CXXFLAGS and LDFLAGS, which meson and CMake both read, so a
    # sanitised main build gives a sanitised Consumer and subproject. A static main build
    # (-DSHARED=OFF) links the installed copy with -Dprefer_static=true and builds the
    # subproject with -Ddefault_library=static (BLASIUS_SHARED=OFF).
    set(root ${WORK_DIR}/subproject)
    set(parent ${root}/parent)
    file(REMOVE_RECURSE ${root})
    file(COPY ${SRC_DIR}/tests/consumers/meson/subproject/ DESTINATION ${parent})
    file(CREATE_LINK ${SRC_DIR} ${parent}/subprojects/blasius SYMBOLIC)
    set(env ${CLEAN_ENV} "PATH=${VENV}/bin:$ENV{PATH}" PKG_CONFIG=${PKG_CONFIG} CC=${CC} CXX=${CXX}
            "CFLAGS=${CONSUMER_C_FLAGS}" "CXXFLAGS=${CONSUMER_CXX_FLAGS}" "LDFLAGS=${CONSUMER_LINK_FLAGS}"
            CMAKE_BUILD_PARALLEL_LEVEL=${JOBS} --unset=CMAKE_GENERATOR --unset=CMAKE_PREFIX_PATH)
    if(NINJA)
        list(APPEND env NINJA=${NINJA})
    endif()
    set(programs prefixed compat)
    if(SHARED)
        set(installed_options "")
        set(kind_option -Ddefault_library=shared)
    else()
        set(installed_options -Dprefer_static=true)
        set(kind_option -Ddefault_library=static)
    endif()

    # 1. The installed copy wins.
    set(bdir ${root}/installed)
    run(${env} PKG_CONFIG_PATH=${STAGE}/lib/pkgconfig ${MESON} setup ${bdir} ${parent} --wrap-mode=nodownload
        ${installed_options})
    expect_match("${RUN_OUTPUT}" "Run-time dependency blasius found: YES" "the parent finds the installed copy")
    expect_no_match("${RUN_OUTPUT}" "Executing subproject" "the parent with an installed copy runs no subproject")
    if(EXISTS ${bdir}/subprojects/blasius)
        message(FATAL_ERROR "the parent with an installed copy configured the subproject: ${bdir}/subprojects/blasius")
    endif()
    run(${env} ${MESON} compile -C ${bdir})
    foreach(program IN LISTS programs)
        run_consumer(${bdir}/${program} lp64)
    endforeach()

    # 2. No installed copy: the fallback builds BLASius through CMake.
    set(bdir ${root}/build)
    set(cmake_args -DBLASIUS_BASELINE_DIR=${BASELINE_DIR} -DBLASIUS_FORTRAN_ADAPTERS=OFF -DBLASIUS_COMMAND=OFF)
    if(WIDTHS)
        list(APPEND cmake_args -DBLASIUS_BASELINE_WIDTHS=${WIDTHS})
    endif()
    list(JOIN cmake_args "," cmake_args)
    run(${env} --unset=PKG_CONFIG_PATH ${MESON} setup ${bdir} ${parent} --wrap-mode=nodownload
        --prefix=${root}/prefix --libdir=lib ${kind_option} -Dblasius:cmake_args=${cmake_args})
    expect_match("${RUN_OUTPUT}" "Executing subproject blasius" "the parent without an installed copy falls back")
    expect_match("${RUN_OUTPUT}" "Dependency blasius for host machine found: YES [^\n]*\\(overridden\\)"
                 "blasius_dep from the subproject")
    run(${env} ${MESON} compile -C ${bdir})
    foreach(program IN LISTS programs)
        run_consumer(${bdir}/${program} lp64)
    endforeach()
    run(${env} ${MESON} install -C ${bdir})
    if(SHARED)
        file(GLOB runtime ${root}/prefix/lib/libblasius.so.* ${root}/prefix/lib/libblasius.*.dylib)
        if(NOT runtime)
            message(FATAL_ERROR "meson install put no versioned libblasius in ${root}/prefix/lib")
        endif()
    endif()
    if(EXISTS ${root}/prefix/include OR EXISTS ${root}/prefix/lib/pkgconfig)
        message(FATAL_ERROR "meson install installed BLASius's development files; only BLASius_Runtime belongs there")
    endif()
    # Nothing in the build tree may serve the installed programs.
    file(RENAME ${root}/prefix ${root}/moved)
    file(RENAME ${bdir} ${bdir}-moved)
    foreach(program IN LISTS programs)
        run_consumer(${root}/moved/bin/${program} lp64)
    endforeach()
    # The CMake build inside it is a full BLASius build tree; keep the disk.
    file(REMOVE_RECURSE ${bdir}-moved)

else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()

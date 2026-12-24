# SPDX-License-Identifier: Apache-2.0
#
# Consumer stand-ins, CMake route. Run by CTest as
# `cmake -P consumers_check.cmake`. The stand-in projects under
# tests/consumers/{linked,loaded} see only the installed package: they are
# configured with CMAKE_PREFIX_PATH=<prefix> and nothing else from this tree.
#
#   -DMODE=install    install the main build into <WORK_DIR>/prefix (the fixture)
#   -DMODE=linked     the `linked` kernels linked to BLASius::blasius: the 44
#                     routines pass the oracle in both layouts; the comparison
#                     runs against COMPARE_LIB when present, and a missing
#                     provider is a clean skip
#   -DMODE=loaded     the `loaded` loader: ?heev_work through dlopen of the
#                     explicit path and of the bare SONAME (the loader's
#                     RUNPATH; LD_LIBRARY_PATH under sanitizers, see below);
#                     the opt-in CBLAS path through BLASius::compat
#
#   -DSRC_DIR=<source>  -DBUILD_DIR=<main build>  -DWORK_DIR=<scratch>
#   -DPREFIX=<install prefix>  -DEXPECT_SONAME=libblasius.so.0.1
#   -DCOMPARE_LIB=<independent LP64 provider, optional>
#   -DCXX=<C++ compiler>  -DCC=<C compiler>
#   -DCONSUMER_C_FLAGS / -DCONSUMER_CXX_FLAGS / -DCONSUMER_LINK_FLAGS (optional;
#       the main build's flags, so a sanitised libblasius links)
cmake_minimum_required(VERSION 3.24)

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
    set(RUN_ERROR "${err}" PARENT_SCOPE)
endfunction()

# Run a stand-in binary. Under the asan preset most UBSan checks recover: a
# report goes to stderr and the run still exits 0. So any report fails the
# test here, recoverable or not. The stand-ins are built
# with -fno-sanitize=function (tests/consumers/CMakeLists.txt): their own
# declarations of the routines are sound but not libblasius's function type.
function(run_standin)
    run(${ARGN})
    if("${RUN_ERROR}" MATCHES "runtime error:[^\n]*")
        message(FATAL_ERROR "UBSan report from ${ARGN}: ${CMAKE_MATCH_0}\n${RUN_ERROR}")
    endif()
    set(RUN_OUTPUT "${RUN_OUTPUT}" PARENT_SCOPE)
    set(RUN_ERROR "${RUN_ERROR}" PARENT_SCOPE)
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

# <text> as a regex that matches it literally. Paths and the SONAME go into the
# expected patterns through this: a build path may hold `+`, `[` or `.`.
function(regex_literal var text)
    string(REGEX REPLACE "([][+.*?()^$|\\\\])" "\\\\\\1" quoted "${text}")
    set(${var} "${quoted}" PARENT_SCOPE)
endfunction()
regex_literal(PREFIX_RE "${PREFIX}")
regex_literal(SONAME_RE "${EXPECT_SONAME}")

# A clean environment: nothing may reach libblasius but the binaries' own paths.
set(CLEAN_ENV ${CMAKE_COMMAND} -E env --unset=LD_LIBRARY_PATH --unset=LD_PRELOAD --unset=BLASIUS_CONFIG
              --unset=BLASIUS_BLAS_LIB --unset=BLASIUS_LAPACK_LIB OPENBLAS_NUM_THREADS=1)

# Configure and build one stand-in project against the installed package.
function(build_standin name dir)
    set(args -S ${SRC_DIR}/tests/consumers/${name} -B ${dir} -G Ninja -DCMAKE_PREFIX_PATH=${PREFIX}
             -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX} -DCMAKE_BUILD_TYPE=RelWithDebInfo
             -DCMAKE_EXPORT_COMPILE_COMMANDS=ON ${ARGN})
    if(CONSUMER_C_FLAGS)
        list(APPEND args "-DCMAKE_C_FLAGS=${CONSUMER_C_FLAGS}")
    endif()
    if(CONSUMER_CXX_FLAGS)
        list(APPEND args "-DCMAKE_CXX_FLAGS=${CONSUMER_CXX_FLAGS}")
    endif()
    if(CONSUMER_LINK_FLAGS)
        list(APPEND args "-DCMAKE_EXE_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}"
                         "-DCMAKE_SHARED_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}")
    endif()
    file(REMOVE_RECURSE ${dir})
    run(${CMAKE_COMMAND} ${args})
    run(${CMAKE_COMMAND} --build ${dir})
    check_no_tree_refs(${dir})
endfunction()

# Nothing in the stand-in builds includes from or links to the BLASius build or
# source tree: their compile and link lines name only the install prefix.
function(check_no_tree_refs dir)
    file(READ ${dir}/build.ninja ninja)
    file(READ ${dir}/compile_commands.json cc)
    foreach(bad IN ITEMS ${SRC_DIR}/include ${SRC_DIR}/src ${SRC_DIR}/python ${BUILD_DIR}/lib/
                         ${BUILD_DIR}/libblasius ${BUILD_DIR}/src ${BUILD_DIR}/include)
        string(FIND "${ninja}${cc}" "${bad}" at)
        if(NOT at EQUAL -1)
            message(FATAL_ERROR "${dir} refers to the BLASius tree (${bad})")
        endif()
    endforeach()
    string(FIND "${ninja}" "${PREFIX}/lib" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "${dir} does not link from the install prefix ${PREFIX}")
    endif()
endfunction()

include(${CMAKE_CURRENT_LIST_DIR}/../shared_object.cmake)

if(MODE STREQUAL "install")
    file(REMOVE_RECURSE ${PREFIX})
    run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${PREFIX})
    if(NOT EXISTS ${PREFIX}/lib/${EXPECT_SONAME})
        message(FATAL_ERROR "the install has no ${PREFIX}/lib/${EXPECT_SONAME}")
    endif()
    message(STATUS "installed into ${PREFIX}")

elseif(MODE STREQUAL "linked")
    set(dir ${WORK_DIR}/linked)
    build_standin(linked ${dir})

    # The kernels carry their own prototypes: blasius_ names, no stock or scipy_ names.
    so_undefined(${dir}/libconsumer_kernels${SO_SUFFIX} names)
    expect_match(";${names};" ";blasius_LAPACKE_dgetrf;" "the kernels reference the prefixed LAPACKE names")
    expect_match(";${names};" ";blasius_cblas_ztrsm;" "the kernels reference the prefixed CBLAS names")
    expect_no_match(";${names};" ";(scipy_|cblas_|LAPACKE_)" "the kernels reference a stock or scipy_ name")
    so_needed(${dir}/libconsumer_kernels${SO_SUFFIX} needed)
    expect_match(";${needed};" ";${SONAME_RE};" "the kernels need the libblasius SONAME")

    set(ENV{BLASIUS_LOG} "")
    if(COMPARE_LIB AND EXISTS "${COMPARE_LIB}")
        run_standin(${CLEAN_ENV} ${dir}/linked_runner ${COMPARE_LIB})
        expect_match("${RUN_OUTPUT}" "COMPARE done: 40 groups" "the comparison against ${COMPARE_LIB} ran")
    else()
        run_standin(${CLEAN_ENV} ${dir}/linked_runner)
        expect_match("${RUN_OUTPUT}" "COMPARE skipped" "the comparison skips without a provider")
        message(STATUS "comparison provider ${COMPARE_LIB} is absent: comparison skipped")
    endif()
    expect_match("${RUN_OUTPUT}" "SUMMARY linked routines=44 layouts=2 failures=0" "the linked stand-in")
    expect_no_match("${RUN_OUTPUT}${RUN_ERROR}" "loaded twice" "duplicate-instance Warning")
    message(STATUS "${RUN_OUTPUT}")

    # An absent comparison provider is a clean skip, not a failure.
    run_standin(${CLEAN_ENV} ${dir}/linked_runner ${WORK_DIR}/no-such-dir/libopenblas.so.0)
    expect_match("${RUN_OUTPUT}" "COMPARE skipped: no comparison provider at" "a missing provider skips")
    expect_match("${RUN_OUTPUT}" "SUMMARY linked routines=44 layouts=2 failures=0" "the run without comparison")

    # libblasius comes from the install prefix.
    if(APPLE)
        run(${CLEAN_ENV} DYLD_PRINT_LIBRARIES=1 ${dir}/linked_runner)
        # dyld prints the versioned file, not the name the program asks for.
        expect_match("${RUN_ERROR}" "${PREFIX_RE}/lib/libblasius\\.[0-9.]+\\.dylib" "libblasius resolves into the install prefix")
    else()
        run(${CLEAN_ENV} ldd ${dir}/linked_runner)
        expect_match("${RUN_OUTPUT}" "${SONAME_RE} => ${PREFIX_RE}/lib/" "libblasius resolves into the install prefix")
    endif()

elseif(MODE STREQUAL "loaded")
    set(dir ${WORK_DIR}/loaded)
    build_standin(loaded ${dir} -DCONSUMER_BLAS_SONAME=${EXPECT_SONAME})

    # The loader links no BLAS and finds libblasius only through its RUNPATH.
    so_needed(${dir}/libloaded_standin${SO_SUFFIX} needed)
    expect_no_match("${needed}" "(blasius|blas|lapack)" "the loader links a BLAS")
    so_search_paths(${dir}/libloaded_standin${SO_SUFFIX} paths)
    expect_match(";${paths};" "^;${PREFIX_RE}/lib;$" "the loader's search path is the install's lib dir")
    if(NOT APPLE)
        run(readelf -dW ${dir}/libloaded_standin.so)
        expect_no_match("${RUN_OUTPUT}" "\\(RPATH\\)" "the loader has a DT_RPATH")
    endif()
    so_undefined(${dir}/libloaded_standin${SO_SUFFIX} names)
    expect_no_match("${names}" "(blasius_|cblas_|LAPACKE_|heev)" "the loader references a BLAS symbol")

    file(REAL_PATH ${PREFIX}/lib/${EXPECT_SONAME} explicit)
    set(compare "")
    if(COMPARE_LIB AND EXISTS "${COMPARE_LIB}")
        set(compare ${COMPARE_LIB})
    endif()
    # dlopen(<path>), as Python passes blasius.get_library().
    run_standin(${CLEAN_ENV} ${dir}/loaded_runner ${explicit} ${compare})
    regex_literal(explicit_re "${explicit}")
    expect_match("${RUN_OUTPUT}" "LOADED ${explicit_re}" "the explicit path is opened")
    expect_match("${RUN_OUTPUT}" "SUMMARY loaded routines=2 failures=0" "?heev_work through the explicit path")
    if(compare)
        expect_match("${RUN_OUTPUT}" "COMPARE done" "the comparison ran")
    endif()
    message(STATUS "${RUN_OUTPUT}")
    # dlopen(<SONAME>), resolved through the loader's own RUNPATH. glibc reads
    # the RUNPATH of the object that calls dlopen, but ASan and TSan intercept
    # dlopen, so the caller glibc sees is the sanitizer runtime (inside the
    # executable with clang, libasan.so/libtsan.so with gcc), never the loader,
    # and the bare-SONAME load would fail. Sanitized builds therefore name the
    # install's lib dir in LD_LIBRARY_PATH, which glibc searches whoever the
    # caller is; unsanitized builds keep the clean environment, so there only
    # the loader's RUNPATH can serve the load.
    set(soname_env ${CLEAN_ENV})
    if("${CONSUMER_CXX_FLAGS} ${CONSUMER_LINK_FLAGS}" MATCHES "-fsanitize=")
        list(APPEND soname_env LD_LIBRARY_PATH=${PREFIX}/lib)
    endif()
    run_standin(${soname_env} ${dir}/loaded_runner --soname ${compare})
    expect_match("${RUN_OUTPUT}" "LOADED ${SONAME_RE}\n" "the bare SONAME is opened")
    expect_match("${RUN_OUTPUT}" "SUMMARY loaded routines=2 failures=0" "?heev_work through the bare SONAME")
    message(STATUS "${RUN_OUTPUT}")

    # The opt-in CBLAS path: stock names settled by compat onto prefixed stubs.
    so_undefined(${dir}/loaded_blas names)
    expect_no_match(";${names};" ";cblas_" "loaded_blas leaves a stock name undefined")
    foreach(sym IN ITEMS cdotc_sub zdotc_sub caxpy zaxpy)
        expect_match(";${names};" ";blasius_cblas_${sym};" "loaded_blas reaches blasius_cblas_${sym}")
    endforeach()
    run_standin(${CLEAN_ENV} ${dir}/loaded_blas)
    expect_match("${RUN_OUTPUT}" "SUMMARY loaded-cblas routines=4 failures=0" "the opt-in CBLAS path")
    message(STATUS "${RUN_OUTPUT}")

else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()

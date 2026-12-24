# SPDX-License-Identifier: Apache-2.0
#
# Standard-name artifacts (ADR 0002): compat, compat64, override, redirect.h,
# blasius-redirect.syms and blasius_check_names. Run by CTest as
# `cmake -P names_check.cmake`, on Linux and macOS. Each mode installs the main build and builds the
# out-of-tree fixture project tests/names against it.
#
#   -DMODE=compat    a stock-header consumer through compat: no undefined
#                    standard names, runs through dispatch; a strong provider
#                    archive before compat wins at zero cost, after it loses;
#                    compat64 reaches the ILP64 stubs; compat + compat64 in one
#                    target fails at configure time
#   -DMODE=fortran   the same for the plain Fortran names (fortran, fortran64)
#   -DMODE=override  override is weak, versioned like libblasius, and an
#                    LD_PRELOAD provider wins over it at zero cost (macOS: a
#                    provider inserted with DYLD_INSERT_LIBRARIES does not win,
#                    unless its own names are weak definitions)
#   -DMODE=check     blasius_check_names fails a bare shared object, passes
#                    compat/override/redirect ones, warns on compat plus a
#                    static provider, honours both opt-outs, reaches targets
#                    in subdirectories
#   -DMODE=redirect  redirect.h and blasius-redirect.syms (ELF only: the map
#                    has no Mach-O spelling) move an unchanged stock-header
#                    object onto the prefixed names
#
#   -DSRC_DIR=<source>  -DBUILD_DIR=<main build>  -DWORK_DIR=<scratch>
#   -DTEST_PROVIDER=<fixture provider library>  -DFORTRAN_PROVIDER=<the same with
#       Fortran names, MODE=fortran>  -DEXPECT_SOVERSION=0.1
#   -DCC=<C compiler>
#   -DCONSUMER_C_FLAGS=<flags>  -DCONSUMER_LINK_FLAGS=<flags>  (optional; the
#       main build's CMAKE_C_FLAGS / CMAKE_EXE_LINKER_FLAGS, for the fixtures)
cmake_minimum_required(VERSION 3.24)
include(${CMAKE_CURRENT_LIST_DIR}/shared_object.cmake)

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
    set(RUN_ALL "${out}\n${err}" PARENT_SCOPE)
endfunction()

# The command must fail; its combined output is RUN_ALL.
function(expect_fail)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(rc EQUAL 0)
        message(FATAL_ERROR "expected failure but succeeded: ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_ALL "${out}\n${err}" PARENT_SCOPE)
endfunction()

# CMake wraps long messages at its own width, so a message is matched with its
# whitespace runs collapsed to one space; \n in a regex means "end of a line"
# only for nm output, which is matched through expect_nm.
function(expect_match text regex what)
    string(REGEX REPLACE "[ \t\r\n]+" " " flat "${text}")
    if(NOT text MATCHES "${regex}" AND NOT flat MATCHES "${regex}")
        message(FATAL_ERROR "${what}: expected /${regex}/ in:\n${text}")
    endif()
endfunction()

function(expect_no_match text regex what)
    if(text MATCHES "${regex}")
        message(FATAL_ERROR "${what}: did not expect /${regex}/ in:\n${text}")
    endif()
endfunction()

# Configure the fixture project against the installed package.
# The main build's compile/link flags: a sanitised libblasius needs the
# sanitizer runtime at the fixture's link step.
set(_flag_args "")
if(CONSUMER_C_FLAGS)
    list(APPEND _flag_args "-DCMAKE_C_FLAGS=${CONSUMER_C_FLAGS}")
endif()
if(CONSUMER_LINK_FLAGS)
    list(APPEND _flag_args "-DCMAKE_EXE_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}"
                           "-DCMAKE_SHARED_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}")
endif()

function(configure dir)
    run(${CMAKE_COMMAND} -S ${SRC_DIR}/tests/names -B ${dir} -G Ninja -DCMAKE_PREFIX_PATH=${prefix}
        -DREF_HEADERS=${SRC_DIR}/include/ref_headers -DCMAKE_C_COMPILER=${CC} ${_flag_args} ${ARGN})
endfunction()

# Run a built fixture, optionally with extra environment, and return its stdout.
function(run_app var exe)
    run(${CMAKE_COMMAND} -E env ${APP_ENV} ${ARGN} ${exe})
    string(STRIP "${RUN_OUTPUT}" out)
    set(${var} "${out}" PARENT_SCOPE)
endfunction()

# Standard names an object or executable leaves undefined.
function(undefined_std var file)
    so_undefined(${file} found)
    list(FILTER found INCLUDE REGEX "^(cblas_|LAPACKE_)")
    set(${var} "${found}" PARENT_SCOPE)
endfunction()

# <list> must, or must not, hold <name>.
function(expect_name list name what)
    if(NOT name IN_LIST ${list})
        message(FATAL_ERROR "${what}: expected ${name} in: ${${list}}")
    endif()
endfunction()

function(expect_no_name list name what)
    if(name IN_LIST ${list})
        message(FATAL_ERROR "${what}: did not expect ${name} in: ${${list}}")
    endif()
endfunction()

file(REMOVE_RECURSE ${WORK_DIR})
file(MAKE_DIRECTORY ${WORK_DIR})
set(prefix ${WORK_DIR}/prefix)
run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${prefix})

# Every standard name, both widths: the map's non-comment lines.
file(STRINGS ${GENERATED_DIR}/cmake/blasius-redirect.syms syms_lines REGEX "^[^#]")
list(LENGTH syms_lines EXPECTED_NAMES)
if(EXPECTED_NAMES LESS 1000)
    message(FATAL_ERROR "blasius-redirect.syms has only ${EXPECTED_NAMES} names")
endif()

# LP64 provider fixture whose ddot answers 2x the dot product, so a result of
# 64 says the call went through dispatch to it (a real BLAS would say 32), and
# an ILP64 one reached through the scipy_/64_ spelling.
set(LP64_ENV BLASIUS_BLAS_LIB=${TEST_PROVIDER} BLASIUS_BLAS_PREFIX=alt_)
set(ILP64_ENV BLASIUS_BLAS_LIB=${TEST_PROVIDER} BLASIUS_BLAS_PREFIX=scipy_ BLASIUS_BLAS_SUFFIX=64_
              BLASIUS_INDEX_WIDTH=ilp64)

if(MODE STREQUAL "compat")
    set(dir ${WORK_DIR}/fixture)
    configure(${dir})
    run(${CMAKE_COMMAND} --build ${dir} --target app_compat app_bypass app_compat_first app_ilp64)

    # The archives: one weak member per name, hidden once linked.
    foreach(archive IN ITEMS libblasius_compat.a libblasius_compat64.a)
        run(ar t ${prefix}/lib/${archive})
        string(REGEX MATCHALL "[^\n]+" members "${RUN_OUTPUT}")
        list(FILTER members EXCLUDE REGEX "^__.SYMDEF") # the index of a Mach-O archive
        list(LENGTH members count)
        if(NOT count EQUAL EXPECTED_NAMES)
            message(FATAL_ERROR "${archive}: expected one member per name (${EXPECTED_NAMES}), found ${count}")
        endif()
        so_archive_names(${prefix}/lib/${archive} weak strong)
        foreach(name IN ITEMS cblas_ddot cblas_ddot_64 LAPACKE_dgesv)
            expect_name(weak ${name} "${archive}: weak names")
        endforeach()
        expect_no_match(";${strong}" ";(cblas_|LAPACKE_)" "${archive} has a strong standard name")
    endforeach()

    # Stock-header object + compat: no undefined standard name, and the call
    # dispatches (alt_ answers twice the dot product).
    undefined_std(std ${dir}/app_compat)
    if(std)
        message(FATAL_ERROR "app_compat leaves standard names undefined: ${std}")
    endif()
    so_undefined(${dir}/app_compat all)
    expect_name(all blasius_cblas_ddot "app_compat references the prefixed stub")
    so_exports(${dir}/app_compat exports)
    expect_no_match("${exports}" "cblas_" "compat trampolines must stay hidden")
    set(APP_ENV ${LP64_ENV})
    run_app(got ${dir}/app_compat)
    if(NOT got STREQUAL "ddot=64")
        message(FATAL_ERROR "app_compat did not dispatch to the configured provider: ${got}")
    endif()

    # A strong provider archive before compat is a Bypass: it answers (42),
    # and the executable never references the prefixed stub. After compat the
    # trampoline is already linked, so compat wins and dispatch answers.
    run_app(got ${dir}/app_bypass)
    if(NOT got STREQUAL "ddot=42")
        message(FATAL_ERROR "the provider archive did not win before compat: ${got}")
    endif()
    so_undefined(${dir}/app_bypass all)
    expect_no_match("${all}" "blasius_cblas_ddot" "the Bypass must not reference the stub")
    run_app(got ${dir}/app_compat_first)
    if(NOT got STREQUAL "ddot=64")
        message(FATAL_ERROR "compat did not win when linked first: ${got}")
    endif()

    # compat64: unsuffixed name, 64-bit integers, ILP64 stubs.
    undefined_std(std ${dir}/app_ilp64)
    if(std)
        message(FATAL_ERROR "app_ilp64 leaves standard names undefined: ${std}")
    endif()
    so_undefined(${dir}/app_ilp64 all)
    expect_name(all blasius_cblas_ddot_64 "app_ilp64 reaches the ILP64 stub")
    expect_no_name(all blasius_cblas_ddot "app_ilp64 must not reach the LP64 stub")
    set(APP_ENV ${ILP64_ENV})
    run_app(got ${dir}/app_ilp64)
    if(NOT got STREQUAL "ddot=32")
        message(FATAL_ERROR "app_ilp64 did not reach the ILP64 provider: ${got}")
    endif()

    # compat + compat64 in one target is rejected when the project is configured.
    expect_fail(${CMAKE_COMMAND} -S ${SRC_DIR}/tests/names -B ${WORK_DIR}/conflict -G Ninja
                -DCMAKE_PREFIX_PATH=${prefix} -DREF_HEADERS=${SRC_DIR}/include/ref_headers
                -DCMAKE_C_COMPILER=${CC} ${_flag_args} -DCONFLICT=ON)
    expect_match("${RUN_ALL}" "BLASIUS_UNSUFFIXED_WIDTH" "the conflict names the property")
    expect_match("${RUN_ALL}" "app_conflict" "the conflict names the target")

elseif(MODE STREQUAL "fortran")
    set(dir ${WORK_DIR}/fixture)
    configure(${dir})
    run(${CMAKE_COMMAND} --build ${dir} --target app_fortran app_fortran_64 app_fortran64 app_fortran_bypass)

    file(STRINGS ${prefix}/include/blasius/fortran_functions.inc rows REGEX "^BL_FORTRAN\\(")
    list(LENGTH rows count)
    math(EXPR EXPECTED_NAMES "2 * ${count}")

    # The archives: one weak hidden member per name, both widths.
    foreach(archive IN ITEMS libblasius_fortran.a libblasius_fortran64.a)
        run(ar t ${prefix}/lib/${archive})
        string(REGEX MATCHALL "[^\n]+" members "${RUN_OUTPUT}")
        list(FILTER members EXCLUDE REGEX "^__.SYMDEF") # the index of a Mach-O archive
        list(LENGTH members count)
        if(NOT count EQUAL EXPECTED_NAMES)
            message(FATAL_ERROR "${archive}: expected one member per name (${EXPECTED_NAMES}), found ${count}")
        endif()
        so_archive_names(${prefix}/lib/${archive} weak strong)
        list(LENGTH weak count)
        if(strong OR NOT count EQUAL EXPECTED_NAMES)
            message(FATAL_ERROR "${archive}: ${count} weak names, not ${EXPECTED_NAMES}; strong ones: ${strong}")
        endif()
        foreach(name IN ITEMS ddot_ ddot_64_ dgemmtr_ xerbla_array_64_)
            expect_name(weak ${name} "${archive}: weak names")
        endforeach()
    endforeach()

    # The names are settled in the program, stay hidden there, and each reaches
    # the entry point of its width. Fixture provider 2 answers twice the dot product.
    foreach(app IN ITEMS "app_fortran blasius_ddot_ lp64" "app_fortran_64 blasius_ddot_64_ ilp64"
                         "app_fortran64 blasius_ddot_64_ ilp64")
        separate_arguments(app)
        list(GET app 0 exe)
        list(GET app 1 stub)
        list(GET app 2 width)
        so_undefined(${dir}/${exe} undefined)
        expect_name(undefined ${stub} "${exe} references its entry point")
        so_exports(${dir}/${exe} exports)
        expect_no_match(";${undefined};${exports}" ";ddot_" "${exe} keeps the plain name to itself")
        set(APP_ENV BLASIUS_BLAS_LIB=${FORTRAN_PROVIDER} BLASIUS_BLAS_PREFIX=fxn_ BLASIUS_INDEX_WIDTH=${width})
        if(width STREQUAL "ilp64")
            list(APPEND APP_ENV BLASIUS_BLAS_SUFFIX=64_)
        endif()
        run_app(got ${dir}/${exe})
        if(NOT got STREQUAL "ddot=64")
            message(FATAL_ERROR "${exe} did not dispatch to the configured provider: ${got}")
        endif()
    endforeach()

    # A strong provider archive before it is a Bypass.
    run_app(got ${dir}/app_fortran_bypass)
    if(NOT got STREQUAL "ddot=42")
        message(FATAL_ERROR "the provider archive did not win before fortran: ${got}")
    endif()

    # One link, one width for names without a suffix: also across the C and the Fortran archives.
    expect_fail(${CMAKE_COMMAND} -S ${SRC_DIR}/tests/names -B ${WORK_DIR}/conflict -G Ninja
                -DCMAKE_PREFIX_PATH=${prefix} -DREF_HEADERS=${SRC_DIR}/include/ref_headers
                -DCMAKE_C_COMPILER=${CC} ${_flag_args} -DCONFLICT_FORTRAN=ON)
    expect_match("${RUN_ALL}" "BLASIUS_UNSUFFIXED_WIDTH" "the conflict names the property")
    expect_match("${RUN_ALL}" "app_conflict_fortran" "the conflict names the target")

elseif(MODE STREQUAL "override")
    set(dir ${WORK_DIR}/fixture)
    configure(${dir})
    set(targets app_override fakepreload)
    if(NOT APPLE)
        list(APPEND targets app_override_as_needed)
    endif()
    run(${CMAKE_COMMAND} --build ${dir} --target ${targets})

    # Versioned in lockstep with libblasius.
    set(so_name libblasius_override.so.${EXPECT_SOVERSION})
    set(main_name libblasius.so.${EXPECT_SOVERSION})
    if(APPLE)
        set(so_name libblasius_override.${EXPECT_SOVERSION}.dylib)
        set(main_name libblasius.${EXPECT_SOVERSION}.dylib)
    endif()
    set(so ${prefix}/lib/${so_name})
    if(NOT IS_SYMLINK ${so})
        message(FATAL_ERROR "missing SONAME symlink ${so}")
    endif()
    so_soname(${so} soname)
    if(NOT soname STREQUAL so_name)
        message(FATAL_ERROR "override SONAME is '${soname}', expected ${so_name}")
    endif()
    so_needed(${so} needed)
    expect_name(needed ${main_name} "override needs libblasius")
    # Every export is a weak standard name; nothing else leaves the library.
    so_exports(${so} exports)
    so_weak_exports(${so} weak_exports)
    set(other ${exports})
    list(FILTER other EXCLUDE REGEX "^(cblas_|LAPACKE_)")
    list(REMOVE_ITEM exports ${weak_exports})
    if(other OR exports)
        message(FATAL_ERROR "override exports '${other};${exports}': only weak standard names allowed")
    endif()
    list(LENGTH weak_exports weak)
    if(NOT weak EQUAL EXPECTED_NAMES)
        message(FATAL_ERROR "override exports ${weak} names, expected ${EXPECTED_NAMES} (LP64 plus _64)")
    endif()

    # The Consumer keeps a dynamic reference and needs the override library.
    so_needed(${dir}/app_override needed)
    expect_name(needed ${so_name} "app_override needs override")
    so_undefined(${dir}/app_override all)
    expect_name(all cblas_ddot "app_override keeps cblas_ddot dynamic")

    # Without a preload the call goes through dispatch; with one it never does.
    # dyld binds a name to the library it was linked from, so on macOS an
    # inserted library with plain (strong) definitions changes nothing.
    set(preload LD_PRELOAD=${dir}/libfakepreload.so)
    set(preloaded "ddot=42")
    if(APPLE)
        set(preload DYLD_INSERT_LIBRARIES=${dir}/libfakepreload.dylib)
        set(preloaded "ddot=64")
    endif()
    set(APP_ENV ${LP64_ENV})
    run_app(got ${dir}/app_override)
    if(NOT got STREQUAL "ddot=64")
        message(FATAL_ERROR "app_override did not dispatch: ${got}")
    endif()
    if(NOT APPLE)
        so_needed(${dir}/app_override_as_needed needed)
        expect_name(needed ${so_name} "app_override_as_needed needs override")
        expect_no_name(needed ${main_name} "app_override_as_needed leaves libblasius to override")
        run_app(got ${dir}/app_override_as_needed --unset=LD_LIBRARY_PATH)
        if(NOT got STREQUAL "ddot=64")
            message(FATAL_ERROR "app_override_as_needed did not dispatch: ${got}")
        endif()
    endif()
    run_app(got ${dir}/app_override ${preload})
    if(NOT got STREQUAL preloaded)
        message(FATAL_ERROR "app_override under ${preload}: expected ${preloaded}, got ${got}")
    endif()

elseif(MODE STREQUAL "check")
    set(dir ${WORK_DIR}/fixture)
    configure(${dir})
    # Everything that must pass, in one build: compat, override, redirect and
    # rewritten objects, the opt-out, and compat beside a static provider.
    run(${CMAKE_COMMAND} --build ${dir})
    expect_match("${RUN_ALL}" "links BLASius::compat and the static archive libfakeprov\\.a"
                 "compat beside a static provider warns")
    so_undefined(${dir}/liblib_compat${SO_SUFFIX} all)
    expect_no_name(all cblas_ddot "lib_compat settles the name")
    so_undefined(${dir}/liblib_override${SO_SUFFIX} all)
    expect_name(all cblas_ddot "lib_override leaves the name to the loader")

    # The failure: cblas_ddot referenced, only BLASius::blasius linked.
    expect_fail(${CMAKE_COMMAND} --build ${dir} --target lib_bare)
    expect_match("${RUN_ALL}" "'lib_bare' references 1 standard CBLAS/LAPACKE name\\(s\\) \\(cblas_ddot\\)"
                 "lib_bare is rejected")
    expect_match("${RUN_ALL}" "links neither BLASius::compat nor BLASius::override" "the message says why")
    expect_match("${RUN_ALL}" "BLASIUS_CHECK_NAMES" "the message names the opt-out")
    # The explicit call (made twice) checks it too.
    expect_fail(${CMAKE_COMMAND} --build ${dir} --target lib_bare_explicit)
    expect_match("${RUN_ALL}" "'lib_bare_explicit' references" "the explicit call is rejected")

    # Opt-out for the whole build.
    configure(${WORK_DIR}/optout -DBLASIUS_CHECK_NAMES=OFF)
    run(${CMAKE_COMMAND} --build ${WORK_DIR}/optout --target lib_bare lib_bare_explicit)

    # A target in a subdirectory is reached by the automatic pass. CMake can only
    # add a post-build command to a target of the current directory, so for
    # this one the check is a sibling target in ALL: the default build fails.
    configure(${WORK_DIR}/subdir -DSUB_BARE=ON)
    expect_fail(${CMAKE_COMMAND} --build ${WORK_DIR}/subdir)
    expect_match("${RUN_ALL}" "'lib_sub_bare' references" "a subdirectory target is rejected")

elseif(MODE STREQUAL "redirect")
    set(dir ${WORK_DIR}/fixture)
    configure(${dir})
    set(apps app_redirect)
    set(libs lib_redirect)
    set(syms_objects "")
    if(APPLE)
        list(APPEND libs stock_obj) # built on ELF as an input of app_syms
    else()
        list(APPEND apps app_syms)
        list(APPEND libs lib_syms)
        set(syms_objects ${dir}/stock_syms.o)
    endif()
    run(${CMAKE_COMMAND} --build ${dir} --target ${apps} ${libs})

    # The unchanged stock object references the standard name ...
    set(plain ${dir}/CMakeFiles/stock_obj.dir/stock_lib.c.o)
    so_undefined(${plain} all)
    expect_name(all cblas_ddot "the stock object references cblas_ddot")
    # ... and neither route leaves it there.
    set(redirected ${dir}/CMakeFiles/stock_redirect_obj.dir/stock_lib.c.o)
    foreach(obj IN ITEMS ${redirected} ${syms_objects})
        undefined_std(std ${obj})
        if(std)
            message(FATAL_ERROR "${obj} still references standard names: ${std}")
        endif()
        so_undefined(${obj} all)
        expect_name(all blasius_cblas_ddot "${obj} references the prefixed stub")
    endforeach()
    # Linked with BLASius::blasius only, both dispatch.
    set(APP_ENV ${LP64_ENV})
    foreach(app IN LISTS apps)
        undefined_std(std ${dir}/${app})
        if(std)
            message(FATAL_ERROR "${app} leaves standard names undefined: ${std}")
        endif()
        run_app(got ${dir}/${app})
        if(NOT got STREQUAL "ddot=64")
            message(FATAL_ERROR "${app} did not dispatch: ${got}")
        endif()
    endforeach()
    # BLASIUS_ILP64 moves the unsuffixed name onto the _64 stub.
    set(ilp64_obj ${WORK_DIR}/stock_ilp64.o)
    run(${CC} -I${SRC_DIR}/include -I${GENERATED_DIR}/include -I${SRC_DIR}/include/ref_headers -DBLASIUS_ILP64
        -include blasius/redirect.h -c ${SRC_DIR}/tests/names/stock_lib.c -o ${ilp64_obj})
    so_undefined(${ilp64_obj} all)
    expect_name(all blasius_cblas_ddot_64 "BLASIUS_ILP64 redirects to the _64 stub")
    # The explicit _64 spelling is redirected too.
    file(WRITE ${WORK_DIR}/suffixed.c "double cblas_ddot_64(long long, const double*, long long, const double*, long long);\n"
         "double f(const double* x) { return cblas_ddot_64(1, x, 1, x, 1); }\n")
    run(${CC} -I${SRC_DIR}/include -I${GENERATED_DIR}/include -include blasius/redirect.h -c ${WORK_DIR}/suffixed.c -o ${WORK_DIR}/suffixed.o)
    so_undefined(${WORK_DIR}/suffixed.o all)
    expect_name(all blasius_cblas_ddot_64 "cblas_ddot_64 redirects to its stub")

else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()

message(STATUS "names_check ${MODE}: ok")

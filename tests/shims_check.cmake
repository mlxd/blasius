# SPDX-License-Identifier: Apache-2.0
#
# Linker-name shims, run by CTest as `cmake -P shims_check.cmake`.
# `-lblasius` against a library directory that holds only the versioned file and
# the shim, with no symlink and no second real copy.
#
#   -DMODE=layout   ELF. Install the main build, build the wheel layout from it
#                   by hand (real file named by its SONAME, the build tree's
#                   shim beside it), then link consumers by the linker name and
#                   by full path with every linker installed (bfd, lld, gold):
#                   DT_NEEDED is the versioned SONAME and the consumer runs.
#                   dlopen of the shim fails cleanly.
#   -DMODE=wheel    ELF. Configure a nested tree with -DBLASIUS_WHEEL_LAYOUT=ON,
#                   install it and check the install is exactly that layout, run
#                   the same link checks on it, build an out-of-tree consumer
#                   through find_package, and (with -DAUDITWHEEL) run auditwheel
#                   over a wheel packed from it.
#   -DMODE=stale    ELF. The check fails when the shim is stale (SONAME changed
#                   without regenerating, a hand-edited INPUT, a symlink).
#   -DMODE=macho    Mach-O shims, generated and linked on any host with
#                   ld64.lld as a proxy for Apple's linker (no SDK needed): the
#                   shim matches the dylib on install name, symbols and archs,
#                   the check fails when it does not, -lblasius links and
#                   records @rpath/libblasius.0.N.dylib. On macOS it runs
#                   Apple's own ld, lipo, otool and tapi instead.
#   -DMODE=macho_native  macOS only: the same link checks with the system
#                   linker against the main build.
#
#   -DSRC_DIR=<source>  -DBUILD_DIR=<main build>  -DWORK_DIR=<scratch>
#   -DEXPECT_SOVERSION=0.1  -DCC=<C compiler>
#   -DCONSUMER_C_FLAGS=<flags>  -DCONSUMER_LINK_FLAGS=<flags>  (optional)
#   -DTBD_FILETYPE=tbd-v4  (macho_native)
#   -DAUDITWHEEL=<auditwheel>  -DPYTEST=<python with pytest>;<args>  (wheel mode, optional;
#                              cmake/Pytest.cmake's BLASIUS_PYTEST)
#   -DTEST_PROVIDER=  (accepted, unused)
#
# A mode that cannot run here (a tool is missing) prints BLASIUS_SKIP, which
# CTest treats as a skip.
cmake_minimum_required(VERSION 3.24)

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
    set(RUN_ALL "${out}\n${err}" PARENT_SCOPE)
endfunction()

function(expect_fail)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(rc EQUAL 0)
        message(FATAL_ERROR "expected failure but succeeded: ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_ALL "${out}\n${err}" PARENT_SCOPE)
endfunction()

# A macro, so return() leaves the script.
macro(skip why)
    message(STATUS "BLASIUS_SKIP: ${why}")
    return()
endmacro()

function(expect_match text regex what)
    string(REGEX REPLACE "[ \t\r\n]+" " " flat "${text}")
    if(NOT flat MATCHES "${regex}")
        message(FATAL_ERROR "${what}: expected /${regex}/ in:\n${text}")
    endif()
endfunction()

set(SHIM_SCRIPT ${SRC_DIR}/cmake/BLASiusShim.cmake)
set(SRC_SHIMS ${SRC_DIR}/tests/shims)
string(REPLACE "." "\\." SOV_RE "${EXPECT_SOVERSION}")

# Flags of the main build's sanitizer presets, so a consumer links a sanitised
# libblasius. `-z defs` is left out then: the runtime is not linked into a
# shared object.
set(cflags "")
set(sanitised FALSE)
if(CONSUMER_C_FLAGS)
    separate_arguments(cflags NATIVE_COMMAND "${CONSUMER_C_FLAGS}")
    if(CONSUMER_C_FLAGS MATCHES "sanitize")
        set(sanitised TRUE)
    endif()
endif()
set(ldflags "")
if(CONSUMER_LINK_FLAGS)
    separate_arguments(ldflags NATIVE_COMMAND "${CONSUMER_LINK_FLAGS}")
endif()

## ELF: link and run checks on a library directory
#
# `libdir` holds libblasius.so.<N> and libblasius_override.so.<N> (real files)
# and the two shims, and nothing else a linker could use.
function(elf_link_checks libdir work)
    set(real ${libdir}/libblasius.so.${EXPECT_SOVERSION})
    set(real_ov ${libdir}/libblasius_override.so.${EXPECT_SOVERSION})
    file(MAKE_DIRECTORY ${work})
    set(defs -Wl,-z,defs)
    if(sanitised)
        set(defs "")
    endif()
    set(ran 0)
    foreach(ld IN ITEMS bfd lld gold)
        find_program(ldprog_${ld} NAMES ld.${ld} NO_CACHE)
        if(NOT ldprog_${ld})
            message(STATUS "linker ${ld}: not installed, skipped")
            continue()
        endif()
        math(EXPR ran "${ran} + 1")
        # name:   -L<dir> -lblasius
        # path:   the versioned file
        # shim:   the shim itself, by full path
        foreach(method IN ITEMS name path shim)
            set(tag ${ld}-${method})
            if(method STREQUAL "name")
                set(link -L${libdir} -lblasius)
            elseif(method STREQUAL "path")
                set(link ${real})
            else()
                set(link ${libdir}/libblasius.so)
            endif()
            run(${CC} ${cflags} -shared -fPIC -fuse-ld=${ld} ${ldflags} -o ${work}/${tag}.so
                ${SRC_SHIMS}/consumer.c ${link} ${defs} -Wl,-rpath,${libdir})
            run(readelf -d ${work}/${tag}.so)
            string(REGEX MATCHALL "Shared library: \\[[^]]*blasius[^]]*\\]" needed "${RUN_OUTPUT}")
            if(NOT needed STREQUAL "Shared library: [libblasius.so.${EXPECT_SOVERSION}]")
                message(FATAL_ERROR "${tag}: DT_NEEDED should be exactly libblasius.so.${EXPECT_SOVERSION}, got: ${needed}")
            endif()
            run(${CC} ${cflags} ${ldflags} -o ${work}/${tag}.exe ${SRC_SHIMS}/main.c ${work}/${tag}.so
                -Wl,-rpath,${work} -Wl,--allow-shlib-undefined)
            run(${CMAKE_COMMAND} -E env --unset=LD_LIBRARY_PATH ${work}/${tag}.exe)
            expect_match("${RUN_OUTPUT}" "^ok [0-9]" "${tag} run")
        endforeach()

        # The override library through its shim; it needs libblasius, linked by name too.
        # Both ways, because distributions differ in the default: with --as-needed the consumer
        # names only the override library, which then has to find libblasius itself.
        foreach(keep IN ITEMS no-as-needed as-needed)
            set(tag ${ld}-override-${keep})
            run(${CC} ${cflags} -shared -fPIC -fuse-ld=${ld} ${ldflags} -o ${work}/${tag}.so
                ${SRC_SHIMS}/consumer_override.c -Wl,--${keep} -L${libdir} -lblasius_override -lblasius ${defs}
                -Wl,-rpath,${libdir})
            run(readelf -d ${work}/${tag}.so)
            string(REGEX MATCHALL "Shared library: \\[[^]]*blasius[^]]*\\]" needed "${RUN_OUTPUT}")
            set(want "Shared library: [libblasius_override.so.${EXPECT_SOVERSION}]")
            if(keep STREQUAL "no-as-needed")
                list(APPEND want "Shared library: [libblasius.so.${EXPECT_SOVERSION}]")
            endif()
            list(SORT needed)
            list(SORT want)
            if(NOT needed STREQUAL want)
                message(FATAL_ERROR "${tag}: DT_NEEDED should be ${want}, got: ${needed}")
            endif()
            run(${CC} ${cflags} ${ldflags} -o ${work}/${tag}.exe ${SRC_SHIMS}/main.c ${work}/${tag}.so
                -Wl,-rpath,${work} -Wl,--allow-shlib-undefined)
            run(${CMAKE_COMMAND} -E env --unset=LD_LIBRARY_PATH ${work}/${tag}.exe)
            expect_match("${RUN_OUTPUT}" "^ok override" "${tag} run")
        endforeach()
    endforeach()
    if(ran LESS 2)
        message(FATAL_ERROR "fewer than two linkers installed; the link test needs bfd and lld")
    endif()

    # dlopen of a shim fails cleanly (and never loads a second copy).
    run(${CC} ${cflags} ${ldflags} -o ${work}/dlopen_shim ${SRC_SHIMS}/dlopen_shim.c ${CMAKE_DL_LIBS})
    foreach(shim IN ITEMS libblasius.so libblasius_override.so)
        run(${work}/dlopen_shim ${libdir}/${shim})
        expect_match("${RUN_OUTPUT}" "dlopen failed cleanly" "dlopen ${shim}")
    endforeach()

    # The stale check, run over the directory as the wheel will hold it.
    foreach(pair IN ITEMS "libblasius.so|${real}" "libblasius_override.so|${real_ov}")
        string(REPLACE "|" ";" pair "${pair}")
        list(GET pair 0 shim)
        list(GET pair 1 lib)
        run(${CMAKE_COMMAND} -DMODE=check -DKIND=elf -DLIB=${lib} -DSHIM=${libdir}/${shim} -P ${SHIM_SCRIPT})
    endforeach()
endfunction()

# Real files, shims, nothing else a linker could use, and no symlink.
function(expect_wheel_layout libdir)
    set(want
            libblasius.so.${EXPECT_SOVERSION} libblasius.so
            libblasius_override.so.${EXPECT_SOVERSION} libblasius_override.so)
    foreach(f IN LISTS want)
        if(NOT EXISTS ${libdir}/${f})
            message(FATAL_ERROR "wheel layout: ${libdir}/${f} is missing")
        endif()
    endforeach()
    file(GLOB_RECURSE all LIST_DIRECTORIES FALSE ${libdir}/*)
    foreach(f IN LISTS all)
        if(IS_SYMLINK ${f})
            message(FATAL_ERROR "wheel layout: ${f} is a symlink")
        endif()
    endforeach()
    file(GLOB so ${libdir}/*.so ${libdir}/*.so.* ${libdir}/*.dylib)
    list(TRANSFORM so REPLACE "^.*/" "")
    list(SORT so)
    set(sorted ${want})
    list(SORT sorted)
    if(NOT so STREQUAL sorted)
        message(FATAL_ERROR "wheel layout: shared-library files are [${so}], expected [${sorted}]")
    endif()
    # The shims are small text, the real files are objects.
    foreach(f IN ITEMS libblasius.so libblasius_override.so)
        file(SIZE ${libdir}/${f} size)
        if(size GREATER 1000)
            message(FATAL_ERROR "wheel layout: ${f} is ${size} bytes; it should be a linker script")
        endif()
    endforeach()
endfunction()

file(REMOVE_RECURSE ${WORK_DIR})
file(MAKE_DIRECTORY ${WORK_DIR})

if(MODE STREQUAL "layout")
    set(prefix ${WORK_DIR}/prefix)
    run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${prefix})
    set(libdir ${WORK_DIR}/layout)
    file(MAKE_DIRECTORY ${libdir})
    foreach(stem IN ITEMS libblasius libblasius_override)
        # The SONAME file exists in either install layout (symlink or real);
        # copy its contents so the layout holds a regular file.
        file(COPY_FILE ${prefix}/lib/${stem}.so.${EXPECT_SOVERSION} ${libdir}/${stem}.so.${EXPECT_SOVERSION})
        file(COPY_FILE ${BUILD_DIR}/shims/${stem}.so ${libdir}/${stem}.so)
    endforeach()
    expect_wheel_layout(${libdir})
    elf_link_checks(${libdir} ${WORK_DIR}/links)

elseif(MODE STREQUAL "wheel")
    set(nested ${WORK_DIR}/build)
    set(prefix ${WORK_DIR}/prefix)
    run(${CMAKE_COMMAND} -S ${SRC_DIR} -B ${nested} -G Ninja -DBLASIUS_WHEEL_LAYOUT=ON
        -DBLASIUS_BASELINE_LINK=none -DBLASIUS_FORTRAN_ADAPTERS=OFF)
    run(${CMAKE_COMMAND} --build ${nested})
    run(${CMAKE_COMMAND} --install ${nested} --prefix ${prefix})
    expect_wheel_layout(${prefix}/lib)
    elf_link_checks(${prefix}/lib ${WORK_DIR}/links)

    # src/compat's install rules alone. In the full install the
    # shim's install(FILES) usually overwrites a stray namelink, unless it judges
    # it "Up-to-date", so the full install only catches one sometimes.
    run(${CMAKE_COMMAND} --install ${nested}/src/compat --prefix ${WORK_DIR}/prefix-compat)
    file(GLOB_RECURSE compat_files LIST_DIRECTORIES FALSE ${WORK_DIR}/prefix-compat/*)
    foreach(f IN LISTS compat_files)
        if(IS_SYMLINK ${f})
            message(FATAL_ERROR "wheel layout: src/compat installs the symlink ${f}")
        endif()
    endforeach()
    if(NOT EXISTS ${WORK_DIR}/prefix-compat/lib/libblasius_override.so.${EXPECT_SOVERSION})
        message(FATAL_ERROR "wheel layout: src/compat did not install libblasius_override.so.${EXPECT_SOVERSION}")
    endif()

    # find_package still works on the wheel layout: the exported target names the
    # versioned real file.
    set(args -S ${SRC_DIR}/tests/consumer -B ${WORK_DIR}/consumer -DCMAKE_PREFIX_PATH=${prefix}
             -DCONSUMER_VERSION=${EXPECT_SOVERSION} -DCONSUMER_MODE=exe
             -DCONSUMER_TEST_INCLUDE=${SRC_DIR}/tests -DCMAKE_C_COMPILER=${CC})
    run(${CMAKE_COMMAND} ${args})
    run(${CMAKE_COMMAND} --build ${WORK_DIR}/consumer --target consumer)
    run(readelf -d ${WORK_DIR}/consumer/consumer)
    expect_match("${RUN_OUTPUT}" "Shared library: \\[libblasius\\.so\\.${SOV_RE}\\]" "find_package consumer DT_NEEDED")

    # Install-time stale guard: a shim that no longer names the library (here: a
    # shim left over from another ABI generation) must stop the install.
    set(good ${nested}/shims/libblasius.so)
    file(READ ${good} good_text)
    file(WRITE ${good} "INPUT(libblasius.so.9.9)\n")
    execute_process(COMMAND ${CMAKE_COMMAND} --install ${nested} --prefix ${WORK_DIR}/prefix-stale
                    RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
    file(WRITE ${good} "${good_text}")
    if(rc EQUAL 0)
        message(FATAL_ERROR "installing a stale shim succeeded")
    endif()
    expect_match("${o}${e}" "stale" "install-time stale check")

    if(AUDITWHEEL AND PYTEST)
        run(${PYTEST} ${SRC_SHIMS}/audit_wheel.py --auditwheel ${AUDITWHEEL}
            --libdir ${prefix}/lib --work ${WORK_DIR}/audit)
        message(STATUS "${RUN_OUTPUT}")
    else()
        message(STATUS "auditwheel not given (-DAUDITWHEEL): the wheel check was not run")
    endif()

elseif(MODE STREQUAL "stale")
    set(d ${WORK_DIR})
    file(WRITE ${d}/x.c "int x_fn(void) { return 1; }\n")
    function(build_lib soname file)
        run(${CC} -shared -fPIC -Wl,-soname,${soname} -o ${d}/${file} ${d}/x.c)
    endfunction()
    function(gen lib shim)
        run(${CMAKE_COMMAND} -DMODE=generate -DKIND=elf -DLIB=${d}/${lib} -DSHIM=${d}/${shim} -P ${SHIM_SCRIPT})
    endfunction()
    function(check lib shim)
        execute_process(COMMAND ${CMAKE_COMMAND} -DMODE=check -DKIND=elf -DLIB=${d}/${lib} -DSHIM=${d}/${shim}
                        -P ${SHIM_SCRIPT} RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
        set(CHECK_RC ${rc} PARENT_SCOPE)
        set(CHECK_OUT "${o}${e}" PARENT_SCOPE)
    endfunction()

    build_lib(libx.so.0.1 libx.so.0.1)
    gen(libx.so.0.1 libx.so)
    file(READ ${d}/libx.so text)
    if(NOT text MATCHES "INPUT\\(libx\\.so\\.0\\.1\\)")
        message(FATAL_ERROR "unexpected shim:\n${text}")
    endif()
    check(libx.so.0.1 libx.so)
    if(NOT CHECK_RC EQUAL 0)
        message(FATAL_ERROR "a fresh shim failed the check:\n${CHECK_OUT}")
    endif()

    # 1. The library is rebuilt as 0.2 and the shim is not regenerated.
    build_lib(libx.so.0.2 libx.so.0.2)
    check(libx.so.0.2 libx.so)
    if(CHECK_RC EQUAL 0)
        message(FATAL_ERROR "a shim naming 0.1 passed against a 0.2 library")
    endif()
    expect_match("${CHECK_OUT}" "stale shim" "stale message")

    # 2. The SONAME changes under an unchanged file name.
    build_lib(libx.so.0.2 libx.so.0.1)
    check(libx.so.0.1 libx.so)
    if(CHECK_RC EQUAL 0)
        message(FATAL_ERROR "a shim passed against a library whose SONAME changed")
    endif()
    expect_match("${CHECK_OUT}" "stale shim" "stale message")

    # 3. Regenerating for the 0.2 library makes it pass again.
    gen(libx.so.0.2 libx.so)
    check(libx.so.0.2 libx.so)
    if(NOT CHECK_RC EQUAL 0)
        message(FATAL_ERROR "a regenerated shim failed the check:\n${CHECK_OUT}")
    endif()

    # 4. A path in the INPUT, a shim that is not a single INPUT, a missing shim,
    #    a symlink.
    file(WRITE ${d}/abs.so "INPUT(${d}/libx.so.0.2)\n")
    check(libx.so.0.2 abs.so)
    if(CHECK_RC EQUAL 0)
        message(FATAL_ERROR "an absolute INPUT passed")
    endif()
    file(WRITE ${d}/two.so "INPUT(libx.so.0.2)\nGROUP(libm.so)\n")
    check(libx.so.0.2 two.so)
    if(CHECK_RC EQUAL 0)
        message(FATAL_ERROR "a script with a second command passed")
    endif()
    check(libx.so.0.2 missing.so)
    if(CHECK_RC EQUAL 0)
        message(FATAL_ERROR "a missing shim passed")
    endif()
    file(CREATE_LINK libx.so ${d}/link.so SYMBOLIC)
    check(libx.so.0.2 link.so)
    if(CHECK_RC EQUAL 0)
        message(FATAL_ERROR "a symlink shim passed")
    endif()
    expect_match("${CHECK_OUT}" "is a symlink" "symlink message")

    # 5. The real libraries of this build: their shims are current.
    foreach(stem IN ITEMS libblasius libblasius_override)
        if(stem STREQUAL "libblasius")
            set(lib ${BUILD_DIR}/${stem}.so.${EXPECT_SOVERSION})
        else()
            set(lib ${BUILD_DIR}/src/compat/${stem}.so.${EXPECT_SOVERSION})
        endif()
        run(${CMAKE_COMMAND} -DMODE=check -DKIND=elf -DLIB=${lib} -DSHIM=${BUILD_DIR}/shims/${stem}.so -P ${SHIM_SCRIPT})
    endforeach()

elseif(MODE STREQUAL "macho")
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
        foreach(tool IN ITEMS clang ld lipo otool)
            execute_process(COMMAND xcrun --find ${tool} OUTPUT_VARIABLE tool_${tool}
                            OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
        endforeach()
        execute_process(COMMAND xcrun --show-sdk-path OUTPUT_VARIABLE sdk
                        OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
        # Apple's ld refuses a dylib without libSystem.
        set(link_system -syslibroot ${sdk} -lSystem)
        set(tapi -DTAPI_KIND=apple -DTAPI_PROGRAM=xcrun)
    else()
        # Everything Mach-O here is a proxy for Apple's tools: clang can target
        # macOS without an SDK, ld64.lld links dylibs, llvm-readtapi stubifies.
        foreach(tool IN ITEMS clang ld64.lld llvm-readtapi llvm-lipo llvm-otool)
            find_program(tool_${tool} NAMES ${tool} NO_CACHE)
            if(NOT tool_${tool})
                skip("${tool} not installed")
            endif()
        endforeach()
        set(tool_ld ${tool_ld64.lld})
        set(tool_lipo ${tool_llvm-lipo})
        set(tool_otool ${tool_llvm-otool})
        set(link_system "")
        set(tapi -DTAPI_KIND=llvm -DTAPI_PROGRAM=${tool_llvm-readtapi})
    endif()
    set(d ${WORK_DIR})
    set(archs arm64 x86_64)
    set(N ${EXPECT_SOVERSION})

    # dylib(<stem> <install-name-version> <source> <archs...>)
    function(dylib stem version src)
        set(fat "")
        foreach(a IN LISTS ARGN)
            run(${tool_clang} --target=${a}-apple-macos15 -c -fPIC ${src} -o ${d}/${stem}.${a}.o)
            run(${tool_ld} -arch ${a} -platform_version macos 15.0 15.0 -dylib
                -install_name @rpath/${stem}.${version}.dylib -current_version ${version}
                -compatibility_version ${version} -o ${d}/${stem}.${version}.${a}.dylib ${d}/${stem}.${a}.o ${link_system})
            list(APPEND fat ${d}/${stem}.${version}.${a}.dylib)
        endforeach()
        run(${tool_lipo} -create ${fat} -output ${d}/lib/${stem}.${version}.dylib)
    endfunction()

    function(tbd_gen filetype stem version)
        run(${CMAKE_COMMAND} -DMODE=generate -DKIND=macho -DLIB=${d}/lib/${stem}.${version}.dylib
            -DSHIM=${d}/lib/${stem}.tbd ${tapi} -DTBD_FILETYPE=${filetype} -P ${SHIM_SCRIPT})
    endfunction()
    function(tbd_check filetype stem version)
        execute_process(COMMAND ${CMAKE_COMMAND} -DMODE=check -DKIND=macho -DLIB=${d}/lib/${stem}.${version}.dylib
                        -DSHIM=${d}/lib/${stem}.tbd ${tapi} -DTBD_FILETYPE=${filetype} -P ${SHIM_SCRIPT}
                        RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
        set(CHECK_RC ${rc} PARENT_SCOPE)
        set(CHECK_OUT "${o}${e}" PARENT_SCOPE)
    endfunction()

    file(MAKE_DIRECTORY ${d}/lib)
    file(WRITE ${d}/b.c "const char* blasius_version(void) { return \"1\"; }\nint blasius_extra(void) { return 2; }\n")
    file(WRITE ${d}/o.c "double cblas_ddot(int n, const double* x, int a, const double* y, int b) { return 0; }\n")
    dylib(libblasius ${N} ${d}/b.c ${archs})
    dylib(libblasius_override ${N} ${d}/o.c ${archs})

    foreach(filetype IN ITEMS tbd-v4 tbd-v5)
        tbd_gen(${filetype} libblasius ${N})
        tbd_gen(${filetype} libblasius_override ${N})
        file(READ ${d}/lib/libblasius.tbd tbd)
        expect_match("${tbd}" "@rpath/libblasius\\.${SOV_RE}\\.dylib" "${filetype} install name")
        expect_match("${tbd}" "_blasius_version" "${filetype} exports")
        expect_match("${tbd}" "_blasius_extra" "${filetype} exports")
        foreach(a IN LISTS archs)
            string(REPLACE "_" "[_-]" a_re "${a}")
            expect_match("${tbd}" "${a_re}" "${filetype} arch ${a}")
        endforeach()

        # Link consumers per arch, by the linker name and by full path.
        foreach(a IN LISTS archs)
            foreach(method IN ITEMS name path)
                set(tag ${filetype}-${a}-${method})
                run(${tool_clang} --target=${a}-apple-macos15 -c -fPIC ${SRC_SHIMS}/consumer.c -o ${d}/${tag}.o)
                if(method STREQUAL "name")
                    set(link -L${d}/lib -lblasius)
                else()
                    set(link ${d}/lib/libblasius.${N}.dylib)
                endif()
                run(${tool_ld} -arch ${a} -platform_version macos 15.0 15.0 -dylib
                    -o ${d}/${tag}.dylib ${d}/${tag}.o ${link} ${link_system} -rpath @loader_path/lib)
                run(${tool_otool} -arch ${a} -L ${d}/${tag}.dylib)
                if(NOT RUN_OUTPUT MATCHES "@rpath/libblasius\\.${SOV_RE}\\.dylib")
                    message(FATAL_ERROR "${tag}: LC_LOAD_DYLIB is not @rpath/libblasius.${N}.dylib:\n${RUN_OUTPUT}")
                endif()
            endforeach()
            # The override dylib's shim.
            set(tag ${filetype}-${a}-override)
            run(${tool_clang} --target=${a}-apple-macos15 -c -fPIC ${SRC_SHIMS}/consumer_override.c -o ${d}/${tag}.o)
            run(${tool_ld} -arch ${a} -platform_version macos 15.0 15.0 -dylib
                -o ${d}/${tag}.dylib ${d}/${tag}.o -L${d}/lib -lblasius_override ${link_system} -rpath @loader_path/lib)
            run(${tool_otool} -arch ${a} -L ${d}/${tag}.dylib)
            if(NOT RUN_OUTPUT MATCHES "@rpath/libblasius_override\\.${SOV_RE}\\.dylib")
                message(FATAL_ERROR "${tag}: LC_LOAD_DYLIB is not the override dylib:\n${RUN_OUTPUT}")
            endif()
        endforeach()

        # Fresh shim passes the check.
        tbd_check(${filetype} libblasius ${N})
        if(NOT CHECK_RC EQUAL 0)
            message(FATAL_ERROR "${filetype}: a fresh .tbd failed the check:\n${CHECK_OUT}")
        endif()

        # Stale: the install name changes (a new ABI generation), a symbol is
        # added, an arch slice is dropped; each time the old shim must fail.
        file(READ ${d}/lib/libblasius.tbd old_tbd)
        file(COPY_FILE ${d}/lib/libblasius.tbd ${d}/old.tbd)

        dylib(libblasius 0.99 ${d}/b.c ${archs})
        tbd_check(${filetype} libblasius 0.99)
        if(CHECK_RC EQUAL 0)
            message(FATAL_ERROR "${filetype}: a .tbd for ${N} passed against the 0.99 dylib")
        endif()
        expect_match("${CHECK_OUT}" "stale shim" "${filetype} stale message")

        file(WRITE ${d}/b2.c "const char* blasius_version(void) { return \"1\"; }\nint blasius_extra(void) { return 2; }\nint blasius_added(void) { return 3; }\n")
        dylib(libblasius ${N} ${d}/b2.c ${archs})
        tbd_check(${filetype} libblasius ${N})
        if(CHECK_RC EQUAL 0)
            message(FATAL_ERROR "${filetype}: a .tbd missing an export passed")
        endif()

        dylib(libblasius ${N} ${d}/b.c arm64)
        tbd_check(${filetype} libblasius ${N})
        if(CHECK_RC EQUAL 0)
            message(FATAL_ERROR "${filetype}: a .tbd with an arch the dylib lacks passed")
        endif()

        # Regenerated, it passes again.
        dylib(libblasius ${N} ${d}/b.c ${archs})
        tbd_gen(${filetype} libblasius ${N})
        tbd_check(${filetype} libblasius ${N})
        if(NOT CHECK_RC EQUAL 0)
            message(FATAL_ERROR "${filetype}: a regenerated .tbd failed the check:\n${CHECK_OUT}")
        endif()
    endforeach()

elseif(MODE STREQUAL "macho_native")
    # macOS only: the system linker (ld-prime) against the main
    # build's dylib and its shim.
    find_program(readtapi NAMES llvm-readtapi NO_CACHE)
    find_program(xcrun NAMES xcrun NO_CACHE)
    if(readtapi)
        set(TAPI_ARGS -DTAPI_KIND=llvm -DTAPI_PROGRAM=${readtapi})
    else()
        set(TAPI_ARGS -DTAPI_KIND=apple -DTAPI_PROGRAM=${xcrun})
    endif()
    set(prefix ${WORK_DIR}/prefix)
    run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${prefix})
    set(libdir ${WORK_DIR}/layout)
    file(MAKE_DIRECTORY ${libdir})
    foreach(stem IN ITEMS libblasius libblasius_override)
        file(COPY_FILE ${prefix}/lib/${stem}.${EXPECT_SOVERSION}.dylib ${libdir}/${stem}.${EXPECT_SOVERSION}.dylib)
        file(COPY_FILE ${BUILD_DIR}/shims/${stem}.tbd ${libdir}/${stem}.tbd)
    endforeach()
    foreach(method IN ITEMS name path)
        set(tag ${method})
        if(method STREQUAL "name")
            set(link -L${libdir} -lblasius)
        else()
            set(link ${libdir}/libblasius.${EXPECT_SOVERSION}.dylib)
        endif()
        run(${CC} ${cflags} -dynamiclib -o ${WORK_DIR}/${tag}.dylib ${SRC_SHIMS}/consumer.c ${link}
            -Wl,-rpath,${libdir})
        run(otool -L ${WORK_DIR}/${tag}.dylib)
        if(NOT RUN_OUTPUT MATCHES "@rpath/libblasius\\.${SOV_RE}\\.dylib")
            message(FATAL_ERROR "${tag}: LC_LOAD_DYLIB is not @rpath/libblasius.${EXPECT_SOVERSION}.dylib:\n${RUN_OUTPUT}")
        endif()
        run(${CC} ${cflags} -o ${WORK_DIR}/${tag}.exe ${SRC_SHIMS}/main.c ${WORK_DIR}/${tag}.dylib
            -Wl,-rpath,${WORK_DIR})
        run(${WORK_DIR}/${tag}.exe)
        expect_match("${RUN_OUTPUT}" "^ok [0-9]" "${tag} run")
    endforeach()
    foreach(stem IN ITEMS libblasius libblasius_override)
        run(${CMAKE_COMMAND} -DMODE=check -DKIND=macho -DLIB=${libdir}/${stem}.${EXPECT_SOVERSION}.dylib
            -DSHIM=${libdir}/${stem}.tbd ${TAPI_ARGS} -DTBD_FILETYPE=${TBD_FILETYPE} -P ${SHIM_SCRIPT})
    endforeach()

else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()

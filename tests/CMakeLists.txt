# SPDX-License-Identifier: Apache-2.0
#
# Library-level tests: packaging, exports, the duplicate-instance guard.
# They exercise the real libblasius, not the internal object library the unit
# tests link. What is under `UNIX AND NOT APPLE` reads or builds ELF files.

if(UNIX AND BLASIUS_SHARED)
    # The read-only Consumer scan and swapped_with_bypass;
    # the override Consumer needs the shared libblasius.
    add_subdirectory(bypass)

    # Two copies of libblasius at different paths in one process.
    add_executable(blasius_duplicate_instance_test test_duplicate_instance.cpp)
    target_link_libraries(blasius_duplicate_instance_test PRIVATE ${CMAKE_DL_LIBS})
    add_dependencies(blasius_duplicate_instance_test blasius)
    add_test(NAME duplicate_instance_guard
             COMMAND blasius_duplicate_instance_test $<TARGET_FILE:blasius>)
endif()

# blasius_add_adapter_pin_library() from an installed package, and static pin archives (ELF only).
if(UNIX)
    add_subdirectory(pin_library)
endif()

if(UNIX AND NOT APPLE)
    # Provider load pipeline fixtures (prime, rebind, init, refusals).
    add_subdirectory(isolation)

    # Static link: registration objects and blasius_register_provider (ADR 0003), on a platform that has them.
    if(BLASIUS_SHARED AND TARGET BLASius::static_openblas_lp64)
        add_subdirectory(static_reg)
    endif()

    # The drop-in libraries (after bypass: its Consumer).
    if(TARGET blasius_scipy_lp64)
        add_subdirectory(dropin)
    endif()

    # The `preload` provider source: fake preloads against
    # the shared libblasius.
    if(BLASIUS_SHARED)
        add_subdirectory(preload)
    endif()

    # Beside libblastrampoline and FlexiBLAS in one process.
    if(BLASIUS_SHARED)
        add_subdirectory(coexistence)
    endif()

    # Which configuration file is read. Linux: its program is watched with a preload.
    if(BLASIUS_SHARED AND BLASIUS_COMMAND AND BLASIUS_INSTALL AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING
            AND NOT BLASIUS_CONFIG_DIR AND NOT CMAKE_C_FLAGS MATCHES "-fsanitize")
        add_subdirectory(config_file)
    endif()
endif()

# The embedded Shipped baseline: a nested tree per
# libblasius kind, each building OpenBLAS at both widths from the source
# this build fetched (`ctest -L embedded`). The aarch64 run is
# tests/embedded/run_aarch64_qemu.sh.
if(UNIX AND NOT CMAKE_CROSSCOMPILING AND TARGET test_gap_provider_active)
    FetchContent_GetProperties(blasius_openblas SOURCE_DIR _emb_openblas_src)
    foreach(_mode IN ITEMS shared static)
        add_test(NAME embedded_baseline_${_mode}
                 COMMAND ${CMAKE_COMMAND}
                         -DMODE=${_mode}
                         -DSRC_DIR=${PROJECT_SOURCE_DIR}
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/embedded-${_mode}
                         -DCC=${CMAKE_C_COMPILER} -DCXX=${CMAKE_CXX_COMPILER}
                         "-DOPENBLAS_SRC=${_emb_openblas_src}"
                         -DARCHIVES=${CMAKE_BINARY_DIR}/openblas-archives
                         -DGAP_PROVIDER=$<TARGET_FILE:test_gap_provider_active>
                         -DNM=${CMAKE_NM} -DREADELF=${CMAKE_READELF} -DSTRIP=${CMAKE_STRIP}
                         "-DCONSUMER_C_FLAGS=${CMAKE_C_FLAGS}" "-DCONSUMER_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
                         "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/embedded/embedded_check.cmake)
        set_tests_properties(embedded_baseline_${_mode} PROPERTIES
                             RUN_SERIAL TRUE LABELS "embedded;package" TIMEOUT 7200)
    endforeach()
endif()

# Packaging, on Linux and macOS (package_check.cmake).
if(UNIX)
    if(APPLE)
        set(_pkg_soname libblasius.${BLASIUS_SOVERSION}.dylib)
        set(_pkg_file libblasius.${PROJECT_VERSION}.dylib)
    else()
        set(_pkg_soname libblasius.so.${BLASIUS_SOVERSION})
        set(_pkg_file libblasius.so.${PROJECT_VERSION})
    endif()
    set(_pkg_common
            -DSRC_DIR=${PROJECT_SOURCE_DIR}
            -DBUILD_DIR=${PROJECT_BINARY_DIR}
            -DEXPECT_SONAME=${_pkg_soname}
            -DEXPECT_FULL=${_pkg_file}
            -DVERSION=${PROJECT_VERSION}
            -DVERSION_FULL=${BLASIUS_VERSION}
            -DBASELINE_LINK=${BLASIUS_BASELINE_LINK}
            -DTEST_PROVIDER=$<TARGET_FILE:test_provider>
            -DLAPACK_SRC=${blasius_ref_lapack_SOURCE_DIR}
            -DCC=${CMAKE_C_COMPILER}
            # Empty when the C library holds the pthread functions (glibc 2.34 and newer).
            -DTHREADS_LIB=${CMAKE_THREAD_LIBS_INIT}
            # The main build's flags (sanitizer presets), so the consumer can link
            # a sanitised libblasius.
            "-DCONSUMER_C_FLAGS=${CMAKE_C_FLAGS}"
            "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}")
    if(TARGET dropin_program)
        list(APPEND _pkg_common -DDROPIN_PROGRAM=$<TARGET_FILE:dropin_program>)
    endif()
    set(_pkg_script ${CMAKE_CURRENT_SOURCE_DIR}/package_check.cmake)

    # These assume the CMake install layout (real file plus symlinks); a main build
    # with BLASIUS_WHEEL_LAYOUT=ON installs the wheel layout, which the shims_*
    # tests check instead.
    if(BLASIUS_SHARED AND NOT BLASIUS_WHEEL_LAYOUT)
        # Install layout, SONAME, exports, out-of-tree consumer, version policy.
        add_test(NAME package_installed_shared
                 COMMAND ${CMAKE_COMMAND} ${_pkg_common} -DMODE=shared
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/pkg-shared -P ${_pkg_script})
    endif()
    # These two configure and build a second BLASius tree, so they are slower.
    add_test(NAME package_parent_build_shared_libs_ignored
             COMMAND ${CMAKE_COMMAND} ${_pkg_common} -DMODE=parent
                     -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/pkg-parent -P ${_pkg_script})
    add_test(NAME package_static_hides_symbols
             COMMAND ${CMAKE_COMMAND} ${_pkg_common} -DMODE=static
                     -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/pkg-static -P ${_pkg_script})
    # A build with no Shipped baseline: no probing, the first call aborts.
    add_test(NAME package_none_aborts_first_call
             COMMAND ${CMAKE_COMMAND} ${_pkg_common} -DMODE=none
                     -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/pkg-none -P ${_pkg_script})
    set_tests_properties(package_parent_build_shared_libs_ignored package_static_hides_symbols
                         package_none_aborts_first_call
                         PROPERTIES RUN_SERIAL TRUE LABELS package)
    if(BLASIUS_SHARED AND NOT BLASIUS_WHEEL_LAYOUT)
        set_tests_properties(package_installed_shared PROPERTIES LABELS package)
    endif()

    # The same checks on a nested tree with the LAPACKE Adapter on, the shipped
    # configuration (the Adapter's renamed netlib objects must not leak exports).
    # Each configures and builds netlib LAPACKE, so they carry the `slow` label and
    # the default test presets exclude it: `ctest -L slow`, `--preset slow`.
    add_test(NAME package_static_hides_symbols_adapter
             COMMAND ${CMAKE_COMMAND} ${_pkg_common} -DMODE=static -DNESTED_ADAPTER=ON
                     -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/pkg-static-adapter -P ${_pkg_script})
    set(_slow_pkg package_static_hides_symbols_adapter)
    if(BLASIUS_SHARED)
        add_test(NAME package_installed_shared_adapter
                 COMMAND ${CMAKE_COMMAND} ${_pkg_common} -DMODE=shared -DNESTED_ADAPTER=ON
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/pkg-shared-adapter -P ${_pkg_script})
        list(APPEND _slow_pkg package_installed_shared_adapter)
    endif()
    set_tests_properties(${_slow_pkg} PROPERTIES RUN_SERIAL TRUE LABELS "slow;package")
endif()

# BLASius under a parent project, through add_subdirectory and FetchContent.
# The parent's baseline is this build's staged shared one and its Reference-LAPACK the
# one this build uses (no OpenBLAS build, no network).
if(NOT CMAKE_CROSSCOMPILING AND BLASIUS_SHARED AND BLASIUS_BASELINE_LINK STREQUAL "shared")
    foreach(_mode IN ITEMS subdir fetch)
        add_test(NAME subproject.${_mode}
                 COMMAND ${CMAKE_COMMAND} -DMODE=${_mode}
                         -DSRC_DIR=${PROJECT_SOURCE_DIR}
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/subproject-${_mode}
                         -DBASELINE_DIR=$<TARGET_FILE_DIR:blasius>/blasius
                         -DLAPACK_SRC=${blasius_ref_lapack_SOURCE_DIR}
                         -DCC=${CMAKE_C_COMPILER} -DCXX=${CMAKE_CXX_COMPILER}
                         "-DCONSUMER_C_FLAGS=${CMAKE_C_FLAGS}" "-DCONSUMER_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
                         "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/subproject/subproject_check.cmake)
        set_tests_properties(subproject.${_mode} PROPERTIES LABELS "subproject;package" RUN_SERIAL TRUE)
    endforeach()
endif()

# The oldest CMake that BLASius supports configures it, with this build's compilers. Opt-in, because
# it needs that CMake: -DBLASIUS_TEST_CMAKE_FLOOR=<cmake 3.24> (docs/DEVELOPMENT.md).
set(BLASIUS_TEST_CMAKE_FLOOR "" CACHE FILEPATH "A CMake 3.24 program, for the test that configures BLASius with it")
if(BLASIUS_TEST_CMAKE_FLOOR AND NOT CMAKE_CROSSCOMPILING)
    if(BLASIUS_FORTRAN_ADAPTERS)
        set(_floor_lapack -DBLASIUS_LAPACK_SRC=${blasius_ref_lapack_SOURCE_DIR})
    else()
        set(_floor_lapack -DBLASIUS_FORTRAN_ADAPTERS=OFF)
    endif()
    add_test(NAME cmake_floor_configures
             COMMAND ${BLASIUS_TEST_CMAKE_FLOOR} --fresh -S ${PROJECT_SOURCE_DIR}
                     -B ${CMAKE_CURRENT_BINARY_DIR}/cmake-floor
                     -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER} -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
                     -DBLASIUS_BASELINE_LINK=none ${_floor_lapack}
                     -DBLASIUS_TESTS=ON -DFETCHCONTENT_SOURCE_DIR_CATCH2=${catch2_SOURCE_DIR})
endif()

# BLASius built in place: BLASIUS_INSTALL, the install components and the
# FIND_PACKAGE_ARGS recipe, on the fixture parent above.
# findpkg, nofind and components install the main build, so they need it built.
if(NOT CMAKE_CROSSCOMPILING AND BLASIUS_SHARED AND BLASIUS_BASELINE_LINK STREQUAL "shared"
   AND NOT BLASIUS_WHEEL_LAYOUT)
    foreach(_mode IN ITEMS runtime installoff findpkg nofind components)
        add_test(NAME subproject.install_${_mode}
                 COMMAND ${CMAKE_COMMAND} -DMODE=${_mode}
                         -DSRC_DIR=${PROJECT_SOURCE_DIR}
                         -DMAIN_BUILD_DIR=${PROJECT_BINARY_DIR}
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/subproject-install-${_mode}
                         -DBASELINE_DIR=$<TARGET_FILE_DIR:blasius>/blasius
                         -DLAPACK_SRC=${blasius_ref_lapack_SOURCE_DIR}
                         -DPIN=${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
                         -DCC=${CMAKE_C_COMPILER} -DCXX=${CMAKE_CXX_COMPILER}
                         "-DCONSUMER_C_FLAGS=${CMAKE_C_FLAGS}" "-DCONSUMER_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
                         "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/subproject/install_check.cmake)
        set_tests_properties(subproject.install_${_mode} PROPERTIES
                             LABELS "subproject;package" RUN_SERIAL TRUE)
    endforeach()
endif()

# Consumer stand-ins, CMake route (label consumer). Before
# tests/python, which registers their wheel route and reads the comparison
# provider set here.
add_subdirectory(consumers)

# Real Fortran callers of the Fortran entry points (label fortran_names).
add_subdirectory(fortran)

# The Fortran modules in a project of their own: fortran_modules.<compiler>.<route>, label
# fortran_modules. The routes are an installed package (pkg-config included) and add_subdirectory;
# `no_names` is add_subdirectory with a libblasius without Fortran names, as on a target that has none.
# The builds of the last two leave the Adapters out: the modules don't need them, and they are most
# of the work. The width modules are generated from Reference-LAPACK, so they get this build's copy. A sanitised libblasius would need its runtime linked first into each program.
if(NOT CMAKE_CROSSCOMPILING AND BLASIUS_SHARED AND BLASIUS_BASELINE_LINK STREQUAL "shared"
   AND NOT BLASIUS_WHEEL_LAYOUT AND NOT CMAKE_C_FLAGS MATCHES "-fsanitize=")
    set(_cases gfortran.installed gfortran.subdirectory gfortran.no_names)
    if(NOT APPLE) # pip has no Flang for macOS on Intel
        list(PREPEND _cases flang.installed flang.subdirectory)
    endif()
    foreach(_case IN LISTS _cases)
        string(REPLACE "." ";" _parts ${_case})
        list(GET _parts 0 _fc)
        list(GET _parts 1 _route)
        set(_names ${BLASIUS_HAVE_FORTRAN_NAMES})
        if(_route STREQUAL "no_names")
            set(_route subdirectory)
            set(_names OFF)
        endif()
        if(NOT _names)
            set(_names OFF)
        else()
            set(_names ON)
        endif()
        blasius_add_pytest(fortran_modules.${_case} ${CMAKE_CURRENT_SOURCE_DIR}/fortran_modules/check_modules.py
            --fc ${_fc} --route ${_route} --names ${_names}
            --main-build ${PROJECT_BINARY_DIR} --baseline $<TARGET_FILE_DIR:blasius>/blasius
            --work ${CMAKE_CURRENT_BINARY_DIR}/fortran_modules-${_case}
            --configure=-DBLASIUS_HAVE_FORTRAN_NAMES=${_names}
            --configure=-DBLASIUS_BASELINE_DIR=$<TARGET_FILE_DIR:blasius>/blasius
            --configure=-DBLASIUS_FORTRAN_ADAPTERS=OFF --configure=-DBLASIUS_LAPACK_SRC=${blasius_ref_lapack_SOURCE_DIR}
            --configure=-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER} --configure=-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER})
        set_tests_properties(fortran_modules.${_case} PROPERTIES
            LABELS "fortran_modules;package" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" RUN_SERIAL TRUE TIMEOUT 3600)
    endforeach()
endif()

# The blasius Python package: blasius_wheel_rpath, and the wheel (label python).
add_subdirectory(python)

# macOS: static registration is refused, with a message.
if(APPLE AND BLASIUS_SHARED)
    add_subdirectory(static_reg)
    # The `preload` source's `named` path over DYLD_INSERT_LIBRARIES, and the
    # configure-time check.
    add_subdirectory(preload)
endif()

# Standard names (ADR 0002): compat, compat64, override, redirect.h, the objcopy
# map and blasius_check_names, and the plain Fortran names (ADR 0014), against an
# installed package. Each mode installs the main build and builds the fixture
# project in tests/names.
if(UNIX AND BLASIUS_SHARED AND NOT BLASIUS_WHEEL_LAYOUT)
    set(_names_modes compat override check redirect)
    set(_names_fortran "")
    if(BLASIUS_HAVE_FORTRAN_NAMES)
        list(APPEND _names_modes fortran)
        set(_names_fortran -DFORTRAN_PROVIDER=$<TARGET_FILE:test_fortran_names_provider_2>)
    endif()
    foreach(_mode IN LISTS _names_modes)
        add_test(NAME names_${_mode}
                 COMMAND ${CMAKE_COMMAND}
                         -DMODE=${_mode}
                         -DSRC_DIR=${PROJECT_SOURCE_DIR}
                         -DGENERATED_DIR=${BLASIUS_GENERATED_DIR}
                         -DBUILD_DIR=${PROJECT_BINARY_DIR}
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/names-${_mode}
                         -DTEST_PROVIDER=$<TARGET_FILE:test_provider> ${_names_fortran}
                         -DEXPECT_SOVERSION=${BLASIUS_SOVERSION}
                         -DCC=${CMAKE_C_COMPILER}
                         "-DCONSUMER_C_FLAGS=${CMAKE_C_FLAGS}"
                         "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/names_check.cmake)
        set_tests_properties(names_${_mode} PROPERTIES LABELS "names")
    endforeach()
endif()

# Linker-name shims: `-lblasius` against a directory that holds
# only the versioned file and the shim. The ELF checks need every linker
# installed (bfd, lld, gold when present); the Mach-O checks cross-link with
# ld64.lld as a proxy for Apple's linker and skip when it is not installed. Real
# ld-prime is a release check, run through the shims_macho_native test on macOS.
if(BLASIUS_SHARED AND TARGET blasius_shims)
    set(_shims_common
            -DSRC_DIR=${PROJECT_SOURCE_DIR}
            -DBUILD_DIR=${PROJECT_BINARY_DIR}
            -DEXPECT_SOVERSION=${BLASIUS_SOVERSION}
            -DCC=${CMAKE_C_COMPILER}
            "-DCONSUMER_C_FLAGS=${CMAKE_C_FLAGS}"
            "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}")
    set(_shims_script ${CMAKE_CURRENT_SOURCE_DIR}/shims_check.cmake)
    # auditwheel comes from the repo tooling venv: pass -DBLASIUS_AUDITWHEEL=<path>.
    set(BLASIUS_AUDITWHEEL "" CACHE FILEPATH "auditwheel executable for the wheel-layout test (optional)")
    # The pytest command line as one -D value; the script splits it back.
    list(JOIN BLASIUS_PYTEST "$<SEMICOLON>" _shims_pytest)
    if(UNIX AND NOT APPLE)
        foreach(_mode IN ITEMS stale layout)
            add_test(NAME shims_${_mode}
                     COMMAND ${CMAKE_COMMAND} ${_shims_common} -DMODE=${_mode}
                             -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/shims-${_mode} -P ${_shims_script})
            set_tests_properties(shims_${_mode} PROPERTIES LABELS "shims")
        endforeach()
        add_test(NAME shims_wheel_layout
                 COMMAND ${CMAKE_COMMAND} ${_shims_common} -DMODE=wheel
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/shims-wheel
                         "-DAUDITWHEEL=${BLASIUS_AUDITWHEEL}" "-DPYTEST=${_shims_pytest}"
                         -P ${_shims_script})
        # It configures and builds a second BLASius tree.
        set_tests_properties(shims_wheel_layout PROPERTIES LABELS "shims;package" RUN_SERIAL TRUE)
    endif()
    # The Mach-O shim itself is built from a proxy dylib, so it runs on any host.
    add_test(NAME shims_macho_proxy
             COMMAND ${CMAKE_COMMAND} ${_shims_common} -DMODE=macho
                     -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/shims-macho -P ${_shims_script})
    set_tests_properties(shims_macho_proxy PROPERTIES LABELS "shims")
    if(APPLE)
        add_test(NAME shims_macho_native
                 COMMAND ${CMAKE_COMMAND} ${_shims_common} -DMODE=macho_native
                         -DTBD_FILETYPE=${BLASIUS_TBD_FILETYPE}
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/shims-macho-native -P ${_shims_script})
        set_tests_properties(shims_macho_native PROPERTIES LABELS "shims;macos-release")
    endif()
    foreach(_t IN ITEMS shims_macho_proxy shims_macho_native)
        if(TEST ${_t})
            set_tests_properties(${_t} PROPERTIES SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
        endif()
    endforeach()
endif()

# blasius.h switch matrix (tests/header/check_header_matrix.py): names default /
# BLASIUS_PREFIXED / BLASIUS_COMPAT, BLASIUS_ILP64, BLASIUS_INT64, the forced
# macro-name path and the static assert, each as C and C++ under gcc and clang.
# Needs only the headers and nm, so it runs on any POSIX host; a compiler that
# is not installed skips its tests. The Mach-O underscore of the asm labels is
# only exercised when this runs on macOS. Each
# check is a pytest module (cmake/Pytest.cmake) that exits 77 when its compiler
# is missing.
if(UNIX)
    # The stock lapacke.h these compile against needs LAPACKE's other headers.
    set(_header_ref_lapack "")
    if(BLASIUS_FORTRAN_ADAPTERS)
        set(_header_ref_lapack --ref-lapack ${blasius_ref_lapack_SOURCE_DIR})
    endif()
    foreach(_cc IN ITEMS gcc clang)
        foreach(_lang IN ITEMS c c++)
            string(REPLACE "+" "p" _lang_id ${_lang})
            blasius_add_pytest(header_matrix_${_cc}_${_lang_id} ${CMAKE_CURRENT_SOURCE_DIR}/header/check_header_matrix.py
                               --cc ${_cc} --lang ${_lang} --src ${PROJECT_SOURCE_DIR} --generated ${BLASIUS_GENERATED_DIR}
                               --work ${CMAKE_CURRENT_BINARY_DIR}/header-${_cc}-${_lang_id} ${_header_ref_lapack})
            set_tests_properties(header_matrix_${_cc}_${_lang_id} PROPERTIES
                                 SKIP_RETURN_CODE 77 LABELS header)
            # Each installed header alone, and all together, in several standards.
            blasius_add_pytest(public_headers_${_cc}_${_lang_id} ${CMAKE_CURRENT_SOURCE_DIR}/header/check_public_headers.py
                               --cc ${_cc} --lang ${_lang} --src ${PROJECT_SOURCE_DIR} --generated ${BLASIUS_GENERATED_DIR}
                               --work ${CMAKE_CURRENT_BINARY_DIR}/public-headers-${_cc}-${_lang_id})
            set_tests_properties(public_headers_${_cc}_${_lang_id} PROPERTIES
                                 SKIP_RETURN_CODE 77 LABELS "header;capi")
        endforeach()
    endforeach()
    # A dropped LAPACKE `info` is a compiler warning through blasius.h only:
    # compile-only checks, one per compiler.
    foreach(_cc IN ITEMS gcc clang)
        blasius_add_pytest(header_nodiscard_${_cc} ${CMAKE_CURRENT_SOURCE_DIR}/header/check_nodiscard.py
                           --cc ${_cc} --src ${PROJECT_SOURCE_DIR} --generated ${BLASIUS_GENERATED_DIR}
                           --work ${CMAKE_CURRENT_BINARY_DIR}/header-nodiscard-${_cc} ${_header_ref_lapack})
        set_tests_properties(header_nodiscard_${_cc} PROPERTIES SKIP_RETURN_CODE 77 LABELS header)
    endforeach()
    # Every public C enum comes from an `enum class … : int` and is listed by the
    # two compiled enum checks below.
    blasius_add_pytest(header_enum_list ${CMAKE_CURRENT_SOURCE_DIR}/header/check_public_enums.py
                       --src ${PROJECT_SOURCE_DIR})
    set_tests_properties(header_enum_list PROPERTIES LABELS "header;capi")
else()
    message(STATUS "header matrix tests skipped: needs a POSIX host")
endif()

# The public C enums: under C++ each has the fixed underlying
# type int (static_asserts, C++20); in C each header still compiles as strict
# C11 and each enum is still int-sized. The checks are the compiles; the test
# runs the trivial programs so a skipped build shows in ctest -L header.
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_executable(blasius_header_enum_int_base header/enum_int_base.cpp)
    target_compile_features(blasius_header_enum_int_base PRIVATE cxx_std_20)
    add_executable(blasius_header_enum_size_c header/enum_size_c.c)
    set_target_properties(blasius_header_enum_size_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    foreach(_t IN ITEMS blasius_header_enum_int_base blasius_header_enum_size_c)
        target_include_directories(${_t} PRIVATE ${PROJECT_SOURCE_DIR}/include ${BLASIUS_GENERATED_INCLUDE_DIRS})
        target_compile_options(${_t} PRIVATE -Wall -Wextra -Werror -pedantic-errors)
        add_test(NAME ${_t} COMMAND ${_t})
        set_tests_properties(${_t} PROPERTIES LABELS "header;capi")
    endforeach()
endif()

# The configuration C ABI: C-only tests against the real
# libblasius, its export list, and a concurrent stress test (`ctest -L capi`).
if(UNIX)
    add_subdirectory(capi)
    # The header-only C++ wrapper over that ABI: `ctest -L cxx`.
    add_subdirectory(cxx)
endif()

# Every test keeps the labels and environment its registration wrote:
# a list value flattened on the way to CTest (Catch2's
# PROPERTIES, a PARSE_ARGV helper) drops a test out of its `ctest -L` set
# without an error. Reads `ctest --show-only=json-v1` of this build tree.
blasius_add_pytest(ctest_properties ${CMAKE_CURRENT_SOURCE_DIR}/ctest_properties/check_ctest_properties.py
                   --ctest ${CMAKE_CTEST_COMMAND} --cmake ${CMAKE_COMMAND} --build-dir ${PROJECT_BINARY_DIR})

# tools/ref_lapack.py, which finds Reference-LAPACK for the generators and checks
# run by hand: its cache, hash check and extraction, on a tarball built locally.
blasius_add_pytest(ref_lapack_cache ${PROJECT_SOURCE_DIR}/tools/ci/test_ref_lapack.py)

# tools/ci/check_release.py, and the switches that keep the GitHub workflows off.
blasius_add_pytest(check_release ${PROJECT_SOURCE_DIR}/tools/ci/test_check_release.py)
# One version in CMakeLists.txt, and every sample, test project and pin that repeats it.
blasius_add_pytest(set_version ${PROJECT_SOURCE_DIR}/tools/test_set_version.py)

# python/PYPI.md, the page on PyPI, is README.md with full links.
blasius_add_pytest(pypi_readme ${PROJECT_SOURCE_DIR}/tools/ci/test_pypi_readme.py)

# tools/generate_sources.py, which writes this build's generated sources.
if(BLASIUS_HAVE_FORTRAN_NAME_MODULES)
    blasius_add_pytest(generate_sources ${PROJECT_SOURCE_DIR}/tools/ci/test_generate_sources.py
                       --ref-lapack ${blasius_ref_lapack_SOURCE_DIR} --generated ${BLASIUS_GENERATED_DIR})
endif()

# tools/gen_fortran_names.py: the Fortran name table it reads out of Reference-LAPACK.
if(BLASIUS_FORTRAN_ADAPTERS)
    blasius_add_pytest(gen_fortran_names ${PROJECT_SOURCE_DIR}/tools/ci/test_gen_fortran_names.py
                       --ref-lapack ${blasius_ref_lapack_SOURCE_DIR})
    # tools/gen_fortran_signatures.py: the entry points' signatures, and the record they are made
    # from against Reference-LAPACK.
    blasius_add_pytest(gen_fortran_signatures ${PROJECT_SOURCE_DIR}/tools/ci/test_gen_fortran_signatures.py
                       --ref-lapack ${blasius_ref_lapack_SOURCE_DIR})
    # tools/gen_fortran_modules.py: the Fortran modules and the argument types it reads.
    blasius_add_pytest(gen_fortran_modules ${PROJECT_SOURCE_DIR}/tools/ci/test_gen_fortran_modules.py
                       --ref-lapack ${blasius_ref_lapack_SOURCE_DIR})
endif()

# BLASIUS_LAPACK_SRC and BLASIUS_OPENBLAS_SRC on small archives, and the URLs in
# docs/BUILDING.md's "Building offline" against the pins.
blasius_add_pytest(source_options ${CMAKE_CURRENT_SOURCE_DIR}/source_options/test_source_options.py
                   --cmake ${CMAKE_COMMAND})

# The correction of the pinned OpenBLAS source, on small stand-in trees.
blasius_add_pytest(openblas_fixes ${CMAKE_CURRENT_SOURCE_DIR}/source_options/test_openblas_fixes.py
                   --cmake ${CMAKE_COMMAND})

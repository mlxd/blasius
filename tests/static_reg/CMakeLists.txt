# SPDX-License-Identifier: Apache-2.0
#
# Static link through registration objects and blasius_register_provider
# (ADR 0003): `ctest -L static_reg`.
#
# The fixtures need no Shipped baseline: a fake Baseline provider serves the
# Gaps, so the same tests run in a BLASIUS_BASELINE_LINK=none cross build
# under qemu (run_aarch64_qemu.sh). macOS does not support static registration
# yet; there, only static_reg.macos_refused.* run, which check the messages.
#
# Also here, beside the fake-provider tests:
#   static_reg.consumer_{package,subdir,fetch}  the registration target through
#       an intermediate static library, for each way of getting BLASius
#       (labels static_reg;package: they install or build BLASius again)
#   static_reg.real_openblas  opt-in: a real static OpenBLAS
#       (-DBLASIUS_TEST_OPENBLAS_STATIC=<libopenblas.a>); skipped without it,
#       a failure under BLASIUS_EXPECT_PROVIDER=openblas
#   static_reg.regen_twice   the generated sources and the objects compiled
#       from them are byte-identical across two regenerations

if(APPLE)
    set(_sr_refused header subdir)
    if(BLASIUS_INSTALL AND BLASIUS_FORTRAN_ADAPTERS)
        list(APPEND _sr_refused package)
    endif()
    foreach(_mode IN LISTS _sr_refused)
        add_test(NAME static_reg.macos_refused.${_mode}
                 COMMAND ${CMAKE_COMMAND} -DMODE=${_mode} -DSRC_DIR=${PROJECT_SOURCE_DIR} -DGENERATED_DIR=${BLASIUS_GENERATED_DIR} -DBUILD_DIR=${PROJECT_BINARY_DIR}
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/refused-${_mode} -DCC=${CMAKE_C_COMPILER} -DCXX=${CMAKE_CXX_COMPILER}
                         -DLAPACK_SRC=${blasius_ref_lapack_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/refused_check.cmake)
        set_tests_properties(static_reg.macos_refused.${_mode} PROPERTIES LABELS static_reg)
    endforeach()
    return()
endif()

include(CheckLinkerFlag)
find_package(Threads REQUIRED)

set(_sr_driver ${CMAKE_CURRENT_SOURCE_DIR}/run_check.cmake)
set(_sr_nm ${CMAKE_NM})
if(NOT _sr_nm)
    set(_sr_nm nm)
endif()

## Fixtures

# Fake static OpenBLAS archives: tag 1 for the executables, tag 3 for the
# shared Consumer. Tag 2 is the same source as a runtime-loadable
# libopenblas.so.0 in a directory of its own, found through LD_LIBRARY_PATH the
# way the openblas preset's first loader name (the run-time soname) would be.
foreach(_tag IN ITEMS 1 3 6)
    add_library(static_reg_fx${_tag} STATIC fake_openblas.c)
    target_compile_definitions(static_reg_fx${_tag} PRIVATE FX_TAG=${_tag})
    set_target_properties(static_reg_fx${_tag} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()
add_library(static_reg_loadable MODULE fake_openblas.c)
target_compile_definitions(static_reg_loadable PRIVATE FX_TAG=2)
set_target_properties(static_reg_loadable PROPERTIES
        PREFIX "lib" OUTPUT_NAME openblas SUFFIX ".so.0"
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/loadable)
add_library(static_reg_baseline MODULE fake_baseline.c)

# A preset-less provider: prefix fk_, suffix 64_, ILP64.
add_library(static_reg_mangled STATIC fake_mangled.c)
set_target_properties(static_reg_mangled PROPERTIES POSITION_INDEPENDENT_CODE ON)

## Programs

# The fake linked whole-archive with its registration object.
add_executable(static_reg_app app.c)
target_compile_definitions(static_reg_app PRIVATE APP_HOOKS)
target_link_libraries(static_reg_app PRIVATE
        BLASius::static_openblas_lp64 "$<LINK_LIBRARY:WHOLE_ARCHIVE,static_reg_fx1>" BLASius::blasius ${CMAKE_DL_LIBS})

# The same fake registered as mkl, whose preset has a prime hook.
if(TARGET BLASius::static_mkl_lp64)
    add_executable(static_reg_mkl_app app.c)
    target_compile_definitions(static_reg_mkl_app PRIVATE APP_HOOKS)
    target_link_libraries(static_reg_mkl_app PRIVATE
            BLASius::static_mkl_lp64 "$<LINK_LIBRARY:WHOLE_ARCHIVE,static_reg_fx6>" BLASius::blasius ${CMAKE_DL_LIBS})
endif()

# The same archive without whole-archive, by each ELF linker.
set(_sr_linkers bfd)
check_linker_flag(C -fuse-ld=lld BLASIUS_HAVE_LLD)
if(BLASIUS_HAVE_LLD)
    list(APPEND _sr_linkers lld)
else()
    message(WARNING "static_reg: lld is not available; the no-whole-archive check runs with GNU ld only")
endif()
foreach(_ld IN LISTS _sr_linkers)
    add_executable(static_reg_nowhole_${_ld} app.c)
    target_link_libraries(static_reg_nowhole_${_ld} PRIVATE
            BLASius::static_openblas_lp64 static_reg_fx1 BLASius::blasius ${CMAKE_DL_LIBS})
    target_link_options(static_reg_nowhole_${_ld} PRIVATE -fuse-ld=${_ld})
endforeach()

# A shared Consumer carrying the fake (tag 3) and its registration object,
# linked whole-archive with --exclude-libs, as docs/STATIC_LINKING.md says; and the
# same without --exclude-libs, to show what that option hides.
foreach(_variant IN ITEMS static_cons static_cons_noexclude)
    add_library(${_variant} SHARED cons.c)
    target_link_libraries(${_variant} PRIVATE
            BLASius::static_openblas_lp64 "$<LINK_LIBRARY:WHOLE_ARCHIVE,static_reg_fx3>" BLASius::blasius)
endforeach()
target_link_options(static_cons PRIVATE "LINKER:--exclude-libs,$<TARGET_FILE_NAME:static_reg_fx3>")

# A static libblasius, from the same objects as the shared one, linked
# whole-archive so its initialiser (the instance guard) is in the program; and
# registrations that run before it.
get_property(_sr_extra GLOBAL PROPERTY BLASIUS_EXTRA_OBJECTS)
add_library(static_reg_libblasius STATIC $<TARGET_OBJECTS:blasius_objects> ${_sr_extra})
set_target_properties(static_reg_libblasius PROPERTIES LINKER_LANGUAGE CXX)
add_executable(static_reg_static_lib static_main.c early_reg.c mangled_reg.c)
target_include_directories(static_reg_static_lib PRIVATE ${PROJECT_SOURCE_DIR}/include ${BLASIUS_GENERATED_INCLUDE_DIRS})
target_link_libraries(static_reg_static_lib PRIVATE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,static_reg_mangled>"
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,static_reg_libblasius>"
        ${CMAKE_DL_LIBS} Threads::Threads)
set_target_properties(static_reg_static_lib PROPERTIES LINKER_LANGUAGE CXX)
if(BLASIUS_HAVE_FORTRAN_NAMES)
    target_compile_definitions(static_reg_static_lib PRIVATE STATIC_REG_FORTRAN)
endif()

## Tests

set(_sr_env BLASIUS_CONFIG= "BLASIUS_DENSE_LP64_BASELINE=$<TARGET_FILE:static_reg_baseline>")
set(_sr_loadable_dir ${CMAKE_CURRENT_BINARY_DIR}/loadable)
set(_sr_tests "")

macro(sr_test name)
    add_test(NAME static_reg.${name} COMMAND ${ARGN})
    list(APPEND _sr_tests static_reg.${name})
endmacro()

# provider = openblas selects the registered copy; static link, init ran,
# prime and rebind did not; thread control through the table.
sr_test(select static_reg_app select)
set_tests_properties(static_reg.select PROPERTIES ENVIRONMENT "${_sr_env};BLASIUS_DENSE_LP64_PROVIDER=openblas")

# ... and a preset's prime hook does not run for it.
if(TARGET static_reg_mkl_app)
    sr_test(no_prime static_reg_mkl_app prime)
    set_tests_properties(static_reg.no_prime PROPERTIES ENVIRONMENT "${_sr_env};BLASIUS_DENSE_LP64_PROVIDER=mkl")
endif()

# A routine the archive lacks is a Gap to the Baseline provider.
sr_test(gap static_reg_app gap)
set_tests_properties(static_reg.gap PROPERTIES ENVIRONMENT "${_sr_env};BLASIUS_DENSE_LP64_PROVIDER=openblas")

# A registered openblas shadows the runtime-loadable libopenblas.so;
# binding=runtime_load picks the loadable one.
sr_test(shadow_registered static_reg_app shadow 1 static_link)
set_tests_properties(static_reg.shadow_registered PROPERTIES
        ENVIRONMENT "${_sr_env};BLASIUS_DENSE_LP64_PROVIDER=openblas;LD_LIBRARY_PATH=${_sr_loadable_dir}")
sr_test(shadow_runtime_load static_reg_app shadow 2 runtime_load)
set_tests_properties(static_reg.shadow_runtime_load PROPERTIES
        ENVIRONMENT "${_sr_env};BLASIUS_DENSE_LP64_PROVIDER=openblas,binding=runtime_load;LD_LIBRARY_PATH=${_sr_loadable_dir}")

# Without whole-archive every entry is null: every routine is a Gap.
foreach(_ld IN LISTS _sr_linkers)
    sr_test(nowhole_${_ld} static_reg_nowhole_${_ld} nowhole)
    set_tests_properties(static_reg.nowhole_${_ld} PROPERTIES
            ENVIRONMENT "${_sr_env};BLASIUS_DENSE_LP64_PROVIDER=openblas,binding=static_link")
endforeach()

# A second Consumer registering openblas lp64 becomes openblas@libstatic_cons.so,
# selectable by that name, logged at Info naming both objects.
list(JOIN _sr_env "|" _sr_env_bar)
list(JOIN CMAKE_CROSSCOMPILING_EMULATOR "|" _sr_emulator)
sr_test(duplicate ${CMAKE_COMMAND} -DMODE=run
        "-DCMD=$<TARGET_FILE:static_reg_app>|dup|$<TARGET_FILE:static_cons>"
        "-DENV=${_sr_env_bar}|BLASIUS_LOG=info|BLASIUS_DENSE_LP64_PROVIDER=openblas@libstatic_cons.so"
        "-DEMULATOR=${_sr_emulator}"
        "-DEXPECT=info.*provider 'openblas' .lp64. is registered by both '[^']*static_reg_app' and '[^']*libstatic_cons.so'. the first keeps the name, the second is 'openblas@libstatic_cons.so'|dup: ok"
        -P ${_sr_driver})

# Registration pins the shared Consumer: still mapped after dlclose.
sr_test(pin static_reg_app pin $<TARGET_FILE:static_cons> $<TARGET_FILE:static_reg_loadable>)
set_tests_properties(static_reg.pin PROPERTIES ENVIRONMENT "${_sr_env}")

# --exclude-libs: the shared Consumer exports none of the provider's names.
# Without it the provider's internals leak (the routines the registration
# object references are hidden either way: a hidden reference makes the
# definition hidden).
set(_sr_provider_names cblas_ddot gotoblas_init openblas_set_num_threads openblas_get_num_threads openblas_get_parallel
                       fx_internal_helper fx_init_calls fx_threads)
list(JOIN _sr_provider_names "|" _sr_provider_names_bar)
sr_test(exclude_libs ${CMAKE_COMMAND} -DMODE=exports -DNM=${_sr_nm} -DLIB=$<TARGET_FILE:static_cons>
        "-DHIDDEN=${_sr_provider_names_bar}" -DEXPORTED=static_cons_marker -P ${_sr_driver})
sr_test(exclude_libs_control ${CMAKE_COMMAND} -DMODE=exports -DNM=${_sr_nm} -DLIB=$<TARGET_FILE:static_cons_noexclude>
        "-DHIDDEN=cblas_ddot|gotoblas_init" -DEXPORTED=fx_internal_helper -P ${_sr_driver})

# A static libblasius whose initialiser runs after the registering constructor.
sr_test(static_libblasius static_reg_static_lib)
set_tests_properties(static_reg.static_libblasius PROPERTIES
        ENVIRONMENT "BLASIUS_CONFIG=;BLASIUS_DENSE_LP64_PROVIDER=early;BLASIUS_DENSE_ILP64_PROVIDER=fakeblas")

set_tests_properties(${_sr_tests} PROPERTIES LABELS "static_reg")

# Registration allocates from constructors, before main and possibly before
# libblasius's own initialisers: run those cases under every allocator too
# (tests/alloc, `ctest -L alloc:`).
if(COMMAND blasius_add_alloc_matrix)
    blasius_add_alloc_matrix(TARGET static_reg_app NAME static_reg.select ARGS select
                             ENVIRONMENT ${_sr_env} BLASIUS_DENSE_LP64_PROVIDER=openblas)
    blasius_add_alloc_matrix(TARGET static_reg_app NAME static_reg.pin
                             ARGS pin $<TARGET_FILE:static_cons> $<TARGET_FILE:static_reg_loadable> ENVIRONMENT ${_sr_env})
    blasius_add_alloc_matrix(TARGET static_reg_static_lib NAME static_reg.static_libblasius
                             ENVIRONMENT BLASIUS_CONFIG= BLASIUS_DENSE_LP64_PROVIDER=early BLASIUS_DENSE_ILP64_PROVIDER=fakeblas)
endif()

## The registration target through an intermediate static library

if(NOT CMAKE_CROSSCOMPILING)
    set(_sr_modes subdir fetch)
    if(NOT BLASIUS_WHEEL_LAYOUT)
        list(PREPEND _sr_modes package)
    endif()
    foreach(_mode IN LISTS _sr_modes)
        add_test(NAME static_reg.consumer_${_mode}
                 COMMAND ${CMAKE_COMMAND} -DMODE=${_mode}
                         -DSRC_DIR=${PROJECT_SOURCE_DIR} -DBUILD_DIR=${PROJECT_BINARY_DIR}
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-${_mode}
                         -DCC=${CMAKE_C_COMPILER} -DCXX=${CMAKE_CXX_COMPILER}
                         "-DCONSUMER_C_FLAGS=${CMAKE_C_FLAGS}" "-DCONSUMER_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
                         "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer_check.cmake)
        set_tests_properties(static_reg.consumer_${_mode} PROPERTIES LABELS "static_reg;package" RUN_SERIAL TRUE)
    endforeach()
endif()

## Opt-in real provider: a static OpenBLAS through BLASius::static_openblas_lp64

set(BLASIUS_TEST_OPENBLAS_STATIC "" CACHE FILEPATH
    "Plain-named static OpenBLAS with LAPACKE (libopenblas.a) for the opt-in static link test")
if(BLASIUS_TEST_OPENBLAS_STATIC AND EXISTS "${BLASIUS_TEST_OPENBLAS_STATIC}")
    add_library(static_reg_real_openblas STATIC IMPORTED)
    set_target_properties(static_reg_real_openblas PROPERTIES IMPORTED_LOCATION "${BLASIUS_TEST_OPENBLAS_STATIC}")
    add_executable(static_reg_real real_openblas.c)
    target_link_libraries(static_reg_real PRIVATE
            BLASius::static_openblas_lp64 "$<LINK_LIBRARY:WHOLE_ARCHIVE,static_reg_real_openblas>" BLASius::blasius
            Threads::Threads m ${CMAKE_DL_LIBS})
    add_test(NAME static_reg.real_openblas COMMAND static_reg_real)
    set_tests_properties(static_reg.real_openblas PROPERTIES
            ENVIRONMENT "BLASIUS_CONFIG=;BLASIUS_DENSE_LP64_PROVIDER=openblas,binding=static_link")
else()
    add_test(NAME static_reg.real_openblas
             COMMAND ${CMAKE_COMMAND} "-DWHAT=a static OpenBLAS (set BLASIUS_TEST_OPENBLAS_STATIC to a libopenblas.a with LAPACKE)"
                     -DWORD=openblas -P ${CMAKE_CURRENT_SOURCE_DIR}/skip_or_fail.cmake)
    set_tests_properties(static_reg.real_openblas PROPERTIES SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
endif()
set_tests_properties(static_reg.real_openblas PROPERTIES LABELS "static_reg;provider")

## Regenerating the objects and targets twice is byte-identical

find_package(Python3 3.11 QUIET COMPONENTS Interpreter)
if(Python3_FOUND AND NOT CMAKE_CROSSCOMPILING)
    add_test(NAME static_reg.regen_twice
             COMMAND ${CMAKE_COMMAND} -DPYTHON=${Python3_EXECUTABLE} -DSRC_DIR=${PROJECT_SOURCE_DIR} -DGENERATED_DIR=${BLASIUS_GENERATED_DIR}
                     -DCC=${CMAKE_C_COMPILER} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/regen
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/regen_check.cmake)
    set_tests_properties(static_reg.regen_twice PROPERTIES LABELS "static_reg;presets")
endif()

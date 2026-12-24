# SPDX-License-Identifier: Apache-2.0
#
# Provider load pipeline fixtures: fake providers through the
# real Swap prepare (refuse_conflicts, open, prime, rebind, init) and the real
# stubs. Each scenario runs `with` its hook and `without` it; the `without`
# run must reproduce the failure. All of them also run under every allocator
# of the allocator matrix (ctest -L alloc:), and under the asan/tsan presets.
#
#   ctest -L pipeline             every fixture, default allocator
#   ctest -L alloc: -R pipeline   the fixtures under each allocator

set(_fx ${CMAKE_CURRENT_SOURCE_DIR}/fixtures)

# Built like a real provider: never sanitizer-instrumented (the copies define
# the same names on purpose), calls through PLT/GOT, GOT inside RELRO.
function(pp_fixture target source)
    cmake_parse_arguments(F "LAZY" "TAG;INT;FAMILY" "DEFS;LINK" ${ARGN})
    add_library(${target} SHARED ${_fx}/${source})
    target_include_directories(${target} PRIVATE ${_fx})
    target_compile_options(${target} PRIVATE -O2 -fsemantic-interposition -fno-sanitize=all)
    set_target_properties(${target} PROPERTIES C_VISIBILITY_PRESET default)
    if(F_LAZY)
        target_link_options(${target} PRIVATE -Wl,-z,lazy)
    else()
        target_link_options(${target} PRIVATE -Wl,-z,relro,-z,now)
    endif()
    if(F_TAG)
        target_compile_definitions(${target} PRIVATE FX_TAG=${F_TAG})
    endif()
    if(F_INT)
        target_compile_definitions(${target} PRIVATE "FX_INT=${F_INT}")
    endif()
    if(F_DEFS)
        target_compile_definitions(${target} PRIVATE ${F_DEFS})
    endif()
    if(F_LINK)
        target_link_libraries(${target} PRIVATE ${F_LINK})
    endif()
endfunction()

pp_fixture(pp_q32 pp_provider.c TAG 2 INT int)
pp_fixture(pp_q64 pp_provider.c TAG 3 INT "long long")
pp_fixture(pp_p32 pp_provider.c TAG 1 INT int)
pp_fixture(pp_p64 pp_provider.c TAG 1 INT "long long")
pp_fixture(pp_g32 pp_provider.c TAG 9 INT int)
pp_fixture(pp_dep64 pp_provider.c TAG 1 INT "long long")
pp_fixture(pp_consumer pp_consumer.c LINK pp_dep64)
pp_fixture(pp_goto_p pp_gotoblas.c TAG 1 INT int)
pp_fixture(pp_goto_g pp_gotoblas.c TAG 9 INT int)
pp_fixture(pp_layer pp_layer.c LAZY)
pp_fixture(pp_lazy pp_lazy.c TAG 1 DEFS "PP_LAYER_PATH=\"$<TARGET_FILE:pp_layer>\"" LINK ${CMAKE_DL_LIBS})
pp_fixture(pp_same32 pp_same.c TAG 4 INT int)
pp_fixture(pp_same64 pp_same.c TAG 5 INT "long long")
# OpenMP runtimes: stand-ins that register themselves on first use and abort with
# `OMP: Error #15` beside a different copy. Named like the real ones (libomp-<hash>.so, libiomp5.so,
# libgomp), so rebinding treats them as the shared runtimes they stand for.
foreach(_rt IN ITEMS "a|omp-ppa|libomp-ppa.so" "b|omp-ppb|libomp-ppb.so" "iomp|iomp5|libiomp5.so")
    string(REPLACE "|" ";" _rt "${_rt}")
    list(GET _rt 0 _id)
    list(GET _rt 1 _out)
    list(GET _rt 2 _file)
    pp_fixture(pp_rt_${_id} pp_omprt.c DEFS "PP_RT_NAME=\"${_file}\"")
    set_target_properties(pp_rt_${_id} PROPERTIES OUTPUT_NAME ${_out})
endforeach()
pp_fixture(pp_rt_gnu pp_omprt.c DEFS PP_GNU=1 "PP_RT_NAME=\"libgomp-pp.so\"")
set_target_properties(pp_rt_gnu PROPERTIES OUTPUT_NAME gomp-pp)
# Providers: each links one copy (LLVM-family a or b, or the libgomp stand-in) and forks by name.
pp_fixture(pp_omp_a pp_ompprov.c TAG 6 INT int DEFS PP_FORK=__kmpc_fork_call LINK pp_rt_a)
pp_fixture(pp_omp_b pp_ompprov.c TAG 7 INT "long long" DEFS PP_FORK=__kmpc_fork_call LINK pp_rt_b)
pp_fixture(pp_omp_gnu pp_ompprov.c TAG 8 INT "long long" DEFS PP_FORK=GOMP_parallel LINK pp_rt_gnu)
# MKL-shaped: maps libiomp5 (global) and its layer on the first call; links neither.
pp_fixture(pp_omp_layer pp_omplayer.c TAG 7 INT "long long" LAZY)
pp_fixture(pp_omp_lazy pp_omplazy.c TAG 7 INT "long long"
           DEFS "PP_RT_PATH=\"$<TARGET_FILE:pp_rt_iomp>\"" "PP_LAYER_PATH=\"$<TARGET_FILE:pp_omp_layer>\"" LINK ${CMAKE_DL_LIBS})
add_dependencies(pp_omp_lazy pp_rt_iomp pp_omp_layer)
add_dependencies(pp_lazy pp_layer)
# The licence rule is build time only: a provider whose
# DT_NEEDED names libquadmath.so.0 loads silently. A stand-in libquadmath.so.0
# (an empty library, not the LGPL one), and a provider that links it.
pp_fixture(pp_fakequadmath pp_quadmath_stub.c)
set_target_properties(pp_fakequadmath PROPERTIES OUTPUT_NAME quadmath VERSION 0 SOVERSION 0)
pp_fixture(pp_qmdep32 pp_provider.c TAG 1 INT int LINK pp_fakequadmath)
# Keep the DT_NEEDED entry whether or not the provider uses the library.
target_link_options(pp_qmdep32 PRIVATE -Wl,--no-as-needed)
# Stand-in for libblasius_override; resolves blasius_* from the executable.
pp_fixture(pp_override pp_override.c)

# ArmPL `_mp` stand-ins: a threaded file that leaves its OpenMP runtime undefined
# (GOMP_parallel, or __kmpc_fork_call for the LLVM-family build) and has no DT_NEEDED on one, as the
# real libarmpl_lp64_mp.so has (docs/findings/armpl-provider.md). The runtime sits in the same directory under the name the preload
# looks for: libgomp.so.1, libomp.so. The GNU tree is laid out as an ArmPL install under a fake root, so
# `armpl` discovery finds it (aarch64 hosts, where that preset is offered).
set(_arm_root ${CMAKE_CURRENT_BINARY_DIR}/fake_armpl/root)
set(_arm_gnu ${_arm_root}/opt/arm/arm-performance-libraries/lib)
set(_arm_llvm ${CMAKE_CURRENT_BINARY_DIR}/fake_armpl/llvm/lib)
function(pp_armpl target source dir out)
    cmake_parse_arguments(A "" "SUFFIX" "ARGS" ${ARGN})
    pp_fixture(${target} ${source} ${A_ARGS})
    set_target_properties(${target} PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${dir} OUTPUT_NAME ${out})
    if(A_SUFFIX)
        set_target_properties(${target} PROPERTIES SUFFIX ${A_SUFFIX})
    endif()
endfunction()
# GNU build: libgomp.so.1 beside the files.
pp_armpl(pp_arm_gomp pp_omprt.c ${_arm_gnu} gomp SUFFIX .so.1 ARGS DEFS PP_GNU=1 "PP_RT_NAME=\"libgomp.so.1\"")
pp_armpl(pp_arm_gnu_mp32 pp_ompprov.c ${_arm_gnu} armpl_lp64_mp ARGS TAG 10 INT int DEFS PP_FORK=GOMP_parallel)
pp_armpl(pp_arm_gnu_mp64 pp_ompprov.c ${_arm_gnu} armpl_ilp64_mp ARGS TAG 12 INT "long long" DEFS PP_FORK=GOMP_parallel)
pp_armpl(pp_arm_gnu_s32 pp_provider.c ${_arm_gnu} armpl_lp64 ARGS TAG 11 INT int)
pp_armpl(pp_arm_gnu_s64 pp_provider.c ${_arm_gnu} armpl_ilp64 ARGS TAG 13 INT "long long")
# LLVM-family build: libomp.so beside the files, `__kmpc_*` undefined in the threaded file.
pp_armpl(pp_arm_omp pp_omprt.c ${_arm_llvm} omp ARGS DEFS "PP_RT_NAME=\"libomp.so\"")
pp_armpl(pp_arm_llvm_mp32 pp_ompprov.c ${_arm_llvm} armpl_lp64_mp ARGS TAG 10 INT int DEFS PP_FORK=__kmpc_fork_call)
pp_armpl(pp_arm_llvm_mp64 pp_ompprov.c ${_arm_llvm} armpl_ilp64_mp ARGS TAG 12 INT "long long" DEFS PP_FORK=__kmpc_fork_call)
pp_armpl(pp_arm_llvm_s64 pp_provider.c ${_arm_llvm} armpl_ilp64 ARGS TAG 13 INT "long long")
# The real thing, opt-in (Arm's own licence: BLASius never downloads it). Name the install's lib directory:
#   cmake ... -DBLASIUS_TEST_ARMPL_DIR=/opt/arm/arm-performance-libraries/lib
# On an aarch64 host (or under qemu-aarch64-static) `ctest -R armpl_real` then runs it; without the
# variable the test skips and says so.
set(BLASIUS_TEST_ARMPL_DIR "" CACHE PATH "lib directory of an ArmPL install (libarmpl_lp64_mp.so) for the opt-in real ArmPL test")

add_executable(blasius_pipeline_fixtures pipeline_fixtures.cpp)
# The prefixed stubs go into the dynamic symbol table, and the override
# stand-in (linked, so in global scope) forwards the plain names to them: the
# process in which stub capture can happen.
set_target_properties(blasius_pipeline_fixtures PROPERTIES ENABLE_EXPORTS ON)
target_include_directories(blasius_pipeline_fixtures PRIVATE ${PROJECT_SOURCE_DIR}/tests)
target_link_libraries(blasius_pipeline_fixtures PRIVATE blasius_objects pp_override ${CMAKE_DL_LIBS})
target_link_options(blasius_pipeline_fixtures PRIVATE -Wl,--no-as-needed)
target_compile_definitions(blasius_pipeline_fixtures PRIVATE
    PP_Q32="$<TARGET_FILE:pp_q32>" PP_Q64="$<TARGET_FILE:pp_q64>"
    PP_P32="$<TARGET_FILE:pp_p32>" PP_P64="$<TARGET_FILE:pp_p64>"
    PP_G32="$<TARGET_FILE:pp_g32>" PP_DEP64="$<TARGET_FILE:pp_dep64>"
    PP_CONSUMER="$<TARGET_FILE:pp_consumer>"
    PP_GOTO_P="$<TARGET_FILE:pp_goto_p>" PP_GOTO_G="$<TARGET_FILE:pp_goto_g>"
    PP_LAZY="$<TARGET_FILE:pp_lazy>" PP_QMDEP32="$<TARGET_FILE:pp_qmdep32>"
    PP_SAME32="$<TARGET_FILE:pp_same32>" PP_SAME64="$<TARGET_FILE:pp_same64>"
    PP_OMP_A="$<TARGET_FILE:pp_omp_a>" PP_OMP_B="$<TARGET_FILE:pp_omp_b>" PP_OMP_GNU="$<TARGET_FILE:pp_omp_gnu>"
    PP_OMP_LAZY="$<TARGET_FILE:pp_omp_lazy>" PP_RT_A="$<TARGET_FILE:pp_rt_a>" PP_RT_B="$<TARGET_FILE:pp_rt_b>"
    PP_MKL_RT="${BLASIUS_TEST_MKL_RT}" PP_AOCL_LIBFLAME="${BLASIUS_TEST_AOCL_LIBFLAME}"
    PP_ARM_ROOT="${_arm_root}" PP_ARM_GNU="${_arm_gnu}" PP_ARM_LLVM="${_arm_llvm}" PP_ARMPL_DIR="${BLASIUS_TEST_ARMPL_DIR}")
add_dependencies(blasius_pipeline_fixtures
    pp_q32 pp_q64 pp_p32 pp_p64 pp_g32 pp_dep64 pp_consumer pp_goto_p pp_goto_g
    pp_layer pp_lazy pp_qmdep32 pp_same32 pp_same64 pp_omp_a pp_omp_b pp_omp_gnu pp_omp_lazy
    pp_arm_gomp pp_arm_gnu_mp32 pp_arm_gnu_mp64 pp_arm_gnu_s32 pp_arm_gnu_s64
    pp_arm_omp pp_arm_llvm_mp32 pp_arm_llvm_mp64 pp_arm_llvm_s64)

set(_pp_scenarios stub_capture cross_provider ctor_window lazy_prime same_names
                  omp_two_runtimes omp_aocl_then_mkl omp_consumer_started named_refusal loaded_wheel loaded_consumer)
foreach(_s IN LISTS _pp_scenarios)
    foreach(_v with without)
        add_test(NAME pipeline.${_s}.${_v} COMMAND blasius_pipeline_fixtures ${_s} ${_v})
        set_tests_properties(pipeline.${_s}.${_v} PROPERTIES LABELS "pipeline;isolation")
        blasius_add_alloc_matrix(TARGET blasius_pipeline_fixtures NAME pipeline.${_s}.${_v} ARGS ${_s} ${_v})
    endforeach()
endforeach()
# What is accepted: there is no failure for a `without` run to reproduce.
foreach(_s IN ITEMS omp_capture omp_gnu_beside omp_idle_mapped)
    add_test(NAME pipeline.${_s} COMMAND blasius_pipeline_fixtures ${_s} with)
    set_tests_properties(pipeline.${_s} PROPERTIES LABELS "pipeline;isolation")
    blasius_add_alloc_matrix(TARGET blasius_pipeline_fixtures NAME pipeline.${_s} ARGS ${_s} with)
endforeach()
# KMP_DUPLICATE_LIB_OK changes nothing: BLASius still refuses.
add_test(NAME pipeline.omp_aocl_then_mkl_dup_ok COMMAND blasius_pipeline_fixtures omp_aocl_then_mkl with)
set_tests_properties(pipeline.omp_aocl_then_mkl_dup_ok PROPERTIES LABELS "pipeline;isolation"
                     ENVIRONMENT "KMP_DUPLICATE_LIB_OK=True")
# ArmPL `_mp` runtime preload. `with` preloads and serves; `without` drops the preload
# (or the check) and must fail as the file does without it: an undefined GOMP_*/__kmpc_* at dlopen
# (a failed Swap, counted as a wrong result), or OMP: Error #15 (an abort).
set(_pp_armpl armpl_mp_gnu armpl_mp_llvm armpl_llvm_conflict armpl_fallback_refused armpl_fallback_open)
foreach(_s IN LISTS _pp_armpl)
    foreach(_v with without)
        add_test(NAME pipeline.${_s}.${_v} COMMAND blasius_pipeline_fixtures ${_s} ${_v})
        set_tests_properties(pipeline.${_s}.${_v} PROPERTIES LABELS "pipeline;isolation;armpl")
        blasius_add_alloc_matrix(TARGET blasius_pipeline_fixtures NAME pipeline.${_s}.${_v} ARGS ${_s} ${_v})
    endforeach()
endforeach()
# threading=serial loads the serial file and preloads nothing: nothing for a `without` run to reproduce.
add_test(NAME pipeline.armpl_serial COMMAND blasius_pipeline_fixtures armpl_serial with)
set_tests_properties(pipeline.armpl_serial PROPERTIES LABELS "pipeline;isolation;armpl")
blasius_add_alloc_matrix(TARGET blasius_pipeline_fixtures NAME pipeline.armpl_serial ARGS armpl_serial with)
# Through the `armpl` word and discovery. ArmPL is for Arm processors, and the word is offered only there:
# on Linux that is aarch64, which run_aarch64_qemu.sh runs under qemu-aarch64-static. `armpl_real` skips
# (code 4) without BLASIUS_TEST_ARMPL_DIR.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    foreach(_s IN ITEMS armpl_word armpl_word_serial armpl_real)
        add_test(NAME pipeline.${_s} COMMAND blasius_pipeline_fixtures ${_s} with)
        set_tests_properties(pipeline.${_s} PROPERTIES LABELS "pipeline;isolation;armpl" SKIP_RETURN_CODE 4)
    endforeach()
endif()
add_test(NAME pipeline.licence_silent COMMAND blasius_pipeline_fixtures licence_silent with)
set_tests_properties(pipeline.licence_silent PROPERTIES LABELS "pipeline;isolation;licensing")

# Real provider: skips (code 4) when libmkl_rt is absent; otherwise measures
# the whole prepare and checks results. BLASIUS_EXPECT_PROVIDER=mkl turns the
# skip into a failure and enforces the 50 ms gate (run it on a quiet machine).
add_test(NAME pipeline.mkl_prepare COMMAND blasius_pipeline_fixtures mkl_prepare with)
set_tests_properties(pipeline.mkl_prepare PROPERTIES LABELS "pipeline;isolation;provider" SKIP_RETURN_CODE 4)

# Real MKL and AOCL, opt-in: they skip (code 4) with the reason unless
# BLASIUS_TEST_MKL_RT and BLASIUS_TEST_AOCL_LIBFLAME name the libraries. Each runs with and without the
# check, and the refusal row again under KMP_DUPLICATE_LIB_OK=True. ThreadSanitizer cannot see into a real
# runtime, so what it reports from inside one is left out.
get_filename_component(_pp_aocl_dir "${BLASIUS_TEST_AOCL_LIBFLAME}" DIRECTORY)
foreach(_s IN ITEMS omp_real_aocl_then_mkl omp_real_mkl_then_aocl)
    foreach(_v with without)
        if(_s STREQUAL "omp_real_mkl_then_aocl" AND _v STREQUAL "without")
            continue() # accepted with or without: nothing for a `without` run to reproduce
        endif()
        add_test(NAME pipeline.${_s}.${_v} COMMAND blasius_pipeline_fixtures ${_s} ${_v})
        set_tests_properties(pipeline.${_s}.${_v} PROPERTIES LABELS "pipeline;isolation;provider" SKIP_RETURN_CODE 4
            ENVIRONMENT "MKL_THREADING_LAYER=INTEL;OMP_NUM_THREADS=4;TSAN_OPTIONS=halt_on_error=1:ignore_noninstrumented_modules=1;LD_LIBRARY_PATH=${_pp_aocl_dir}")
    endforeach()
endforeach()
add_test(NAME pipeline.omp_real_aocl_then_mkl.dup_ok COMMAND blasius_pipeline_fixtures omp_real_aocl_then_mkl with)
set_tests_properties(pipeline.omp_real_aocl_then_mkl.dup_ok PROPERTIES LABELS "pipeline;isolation;provider" SKIP_RETURN_CODE 4
    ENVIRONMENT "MKL_THREADING_LAYER=INTEL;OMP_NUM_THREADS=4;TSAN_OPTIONS=halt_on_error=1:ignore_noninstrumented_modules=1;KMP_DUPLICATE_LIB_OK=True;LD_LIBRARY_PATH=${_pp_aocl_dir}")

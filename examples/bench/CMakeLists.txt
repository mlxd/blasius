# SPDX-License-Identifier: Apache-2.0
# Benchmarks — one kernel source, three binding modes.
#
# The point of comparison is what a BLAS call costs depending on how it was
# bound, and what each provider delivers once bound. See run_benchmarks.sh for
# the matrix and README.md for how to read the numbers.

# --- dispatched: the ordinary BLASius surface -------------------------------
add_executable(bench_dispatched blas_bench.c)
target_compile_definitions(bench_dispatched PRIVATE BENCH_DISPATCH)
target_link_libraries(bench_dispatched PRIVATE blasius)

# --- dynamic: hand-rolled dlopen/dlsym, no BLASius --------------------------
add_executable(bench_dynamic blas_bench.c)
target_compile_definitions(bench_dynamic PRIVATE BENCH_DYNAMIC)
target_link_libraries(bench_dynamic PRIVATE ${CMAKE_DL_LIBS})

if(UNIX AND NOT APPLE)
    target_link_libraries(bench_dispatched PRIVATE m)
    target_link_libraries(bench_dynamic PRIVATE m)
endif()

# --- static: provider on the link line, no BLASius --------------------------
#
# Only unmangled providers can be bound this way. The numpy/scipy wheel builds
# export scipy_cblas_dgemm, not cblas_dgemm, so there is nothing for the linker
# to resolve against — they are reachable only through dlsym-with-mangling
# (bench_dynamic) or BLASius (bench_dispatched). That asymmetry is the point.

function(add_static_bench name provider)
    add_executable(${name} blas_bench.c)
    # BLASIUS_COMPAT: the header references the standard unprefixed names, which
    # the provider on the link line defines.
    target_compile_definitions(${name} PRIVATE BENCH_STATIC BLASIUS_COMPAT)
    # Provider first on the link line, then blasius for the header path only.
    target_link_libraries(${name} PRIVATE ${provider} ${CMAKE_DL_LIBS})
    target_include_directories(${name} PRIVATE ${blasius_SOURCE_DIR}/include ${BLASIUS_GENERATED_INCLUDE_DIRS})
    if(UNIX AND NOT APPLE)
        target_link_libraries(${name} PRIVATE m)
    endif()
    get_filename_component(provider_dir "${provider}" DIRECTORY)
    if(provider_dir)
        set_target_properties(${name} PROPERTIES BUILD_RPATH "${provider_dir}")
    endif()
endfunction()

find_library(EXAMPLE_SYSTEM_BLAS NAMES openblas cblas blas)
if(EXAMPLE_SYSTEM_BLAS)
    add_static_bench(bench_static_openblas "${EXAMPLE_SYSTEM_BLAS}")
    message(STATUS "bench: static openblas -> ${EXAMPLE_SYSTEM_BLAS}")
endif()

# oneMKL: `pip install mkl` drops a versioned soname (libmkl_rt.so.3) with no
# unversioned symlink, so find_library cannot see it — glob instead, and let
# the caller override.
set(EXAMPLE_MKL_LIB "" CACHE FILEPATH "libmkl_rt to link the static MKL benchmark against")
if(NOT EXAMPLE_MKL_LIB)
    file(GLOB _mkl_candidates
        "${CMAKE_CURRENT_SOURCE_DIR}/../.venv/lib/libmkl_rt.so*"
        "$ENV{MKLROOT}/lib/libmkl_rt.so*"
        "/opt/intel/oneapi/mkl/*/lib/libmkl_rt.so*"
        "/opt/intel/oneapi/mkl/*/lib/intel64/libmkl_rt.so*"
    )
    if(_mkl_candidates)
        list(GET _mkl_candidates 0 EXAMPLE_MKL_LIB)
    endif()
endif()

if(EXAMPLE_MKL_LIB AND EXISTS "${EXAMPLE_MKL_LIB}")
    add_static_bench(bench_static_mkl "${EXAMPLE_MKL_LIB}")
    message(STATUS "bench: static mkl -> ${EXAMPLE_MKL_LIB}")
else()
    message(STATUS "bench: no libmkl_rt found, skipping the static MKL benchmark")
endif()

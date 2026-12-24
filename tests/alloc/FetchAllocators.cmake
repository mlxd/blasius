# SPDX-License-Identifier: Apache-2.0
#
# Pinned third-party allocators for the test matrix. Included only when
# BLASIUS_ALLOC_MATRIX is ON; nothing is downloaded at configure time. Each
# is built at `cmake --build` time into the build tree by ExternalProject
# (shared library, never installed with BLASIUS), from a release archive
# pinned by version and SHA-256. Licences, checked before pinning:
#
#   mimalloc   MIT       https://github.com/microsoft/mimalloc
#   jemalloc   BSD-2     https://github.com/jemalloc/jemalloc
#   tcmalloc   BSD-3     https://github.com/gperftools/gperftools
#
# To bump a version: change the URL, download it, and put the output of
# `sha256sum <archive>` in the matching URL_HASH.

include(ExternalProject)

cmake_host_system_information(RESULT _phys QUERY NUMBER_OF_PHYSICAL_CORES)
set(BLASIUS_ALLOC_BUILD_JOBS "${_phys}" CACHE STRING
    "Parallel jobs for building the allocators (physical cores)")

set(_ext "${CMAKE_BINARY_DIR}/alloc-ext")
set(_dl "${BLASIUS_ALLOC_DOWNLOAD_DIR}")

set(_cmake_fwd -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON)
if(CMAKE_C_COMPILER)
    list(APPEND _cmake_fwd -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER})
endif()
if(CMAKE_CXX_COMPILER)
    list(APPEND _cmake_fwd -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER})
endif()

# --- mimalloc ------------------------------------------------------------
set(_mi_lib "${_ext}/mimalloc/lib/libmimalloc.so")
ExternalProject_Add(blasius_ext_mimalloc
    URL https://github.com/microsoft/mimalloc/archive/refs/tags/v3.6.1.tar.gz
    URL_HASH SHA256=2672e6a99d4579fb4bb32d9de0d63aa424ce600d31fbfaf06eb74d940d2e07a6
    DOWNLOAD_NAME mimalloc-v3.6.1.tar.gz
    DOWNLOAD_DIR ${_dl}
    PREFIX ${_ext}/mimalloc-build
    INSTALL_DIR ${_ext}/mimalloc
    CMAKE_ARGS ${_cmake_fwd}
        -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
        -DCMAKE_INSTALL_LIBDIR=lib
        -DMI_BUILD_SHARED=ON -DMI_BUILD_STATIC=OFF -DMI_BUILD_OBJECT=OFF
        -DMI_BUILD_TESTS=OFF -DMI_OVERRIDE=ON
    BUILD_BYPRODUCTS ${_mi_lib}
)

# --- tcmalloc (gperftools, minimal build: no profilers, no libunwind) -----
set(_tc_lib "${_ext}/tcmalloc/lib/libtcmalloc_minimal.so")
ExternalProject_Add(blasius_ext_tcmalloc
    URL https://github.com/gperftools/gperftools/releases/download/gperftools-2.19.3/gperftools-2.19.3.tar.gz
    URL_HASH SHA256=7c8112efa6f7afb51d3ef0f4d5f307f16e8acd670bc63a88abf8260775d3eead
    DOWNLOAD_NAME gperftools-2.19.3.tar.gz
    DOWNLOAD_DIR ${_dl}
    PREFIX ${_ext}/tcmalloc-build
    INSTALL_DIR ${_ext}/tcmalloc
    CMAKE_ARGS ${_cmake_fwd}
        -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
        -DCMAKE_INSTALL_LIBDIR=lib
        -DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF
        -DGPERFTOOLS_BUILD_CPU_PROFILER=OFF -DGPERFTOOLS_BUILD_HEAP_PROFILER=OFF
        -DGPERFTOOLS_BUILD_HEAP_CHECKER=OFF -DGPERFTOOLS_BUILD_DEBUGALLOC=OFF
    # The CMake build has no usable install rule: copy the one library.
    INSTALL_COMMAND ${CMAKE_COMMAND} -E make_directory <INSTALL_DIR>/lib
            COMMAND ${CMAKE_COMMAND} -E copy <BINARY_DIR>/libtcmalloc_minimal.so <INSTALL_DIR>/lib/
    BUILD_BYPRODUCTS ${_tc_lib}
)

# --- jemalloc (autotools release tarball, so no autoconf needed) ----------
set(_je_lib "${_ext}/jemalloc/lib/libjemalloc.so")
ExternalProject_Add(blasius_ext_jemalloc
    URL https://github.com/jemalloc/jemalloc/releases/download/5.4.0/jemalloc-5.4.0.tar.bz2
    URL_HASH SHA256=200776fac271093e7c2f21edd6d62657ecd2be578d9328633f2a86bfa6ef4f1d
    DOWNLOAD_NAME jemalloc-5.4.0.tar.bz2
    DOWNLOAD_DIR ${_dl}
    PREFIX ${_ext}/jemalloc-build
    INSTALL_DIR ${_ext}/jemalloc
    CONFIGURE_COMMAND <SOURCE_DIR>/configure --prefix=<INSTALL_DIR> --disable-doc
        "CC=${CMAKE_C_COMPILER}" "CXX=${CMAKE_CXX_COMPILER}"
    BUILD_COMMAND make -j${BLASIUS_ALLOC_BUILD_JOBS} build_lib_shared
    INSTALL_COMMAND make install_lib_shared install_include
    BUILD_BYPRODUCTS ${_je_lib}
)

blasius_register_allocator(tcmalloc "${_tc_lib}" "tcmalloc")
blasius_register_allocator(jemalloc "${_je_lib}" "jemalloc")
blasius_register_allocator(mimalloc "${_mi_lib}" "mimalloc")

# One target for "all matrix allocators built".
add_custom_target(blasius_alloc_libs DEPENDS
    blasius_ext_tcmalloc blasius_ext_jemalloc blasius_ext_mimalloc)

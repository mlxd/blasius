# SPDX-License-Identifier: Apache-2.0
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.24)

project("blasius"
        VERSION 0.2.0
        DESCRIPTION "BLAS dynamic dispatch wrapper"
        LANGUAGES CXX C
)
# `-dev` between releases, empty in a release: project() takes numbers only. BLASIUS_VERSION is what
# the library says of itself. tools/set_version.py sets both lines, and the files that repeat them.
set(BLASIUS_VERSION_MARK "-dev")
set(BLASIUS_VERSION "${PROJECT_VERSION}${BLASIUS_VERSION_MARK}")

## Build type
#
# CMake's own default is no optimisation at all. Built on its own, BLASius
# defaults to Release; as a subproject it takes the parent's build type.
# CMAKE_BUILD_TYPE=None keeps CMake's plain flags, as distribution packages want.
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Debug, Release, RelWithDebInfo, MinSizeRel or None" FORCE)
endif()

## Wheel and sdist builds (scikit-build-core sets SKBUILD)
#
# The `blasius` wheel exists for Linux x86_64 and aarch64 and macOS arm64, and
# macOS x86_64 builds from the sdist. Anything else fails
# here, before any download, instead of deep in the OpenBLAS build. The CMake
# package itself is not limited by this.
if(SKBUILD)
    string(TOLOWER "${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}" _blasius_wheel_platform)
    if(NOT _blasius_wheel_platform MATCHES "^(linux-(x86_64|amd64|aarch64|arm64)|darwin-(arm64|x86_64))$")
        message(FATAL_ERROR "blasius: the Python package does not support ${CMAKE_SYSTEM_NAME} "
                "${CMAKE_SYSTEM_PROCESSOR}. Supported: Linux x86_64 and aarch64, macOS arm64 and "
                "x86_64. Elsewhere, build the CMake package from source instead (docs/WHEELS.md).")
    endif()
    # Every wheel carries libblasius shared and both Shipped baselines as
    # shared files (pyproject.toml); static is never in a wheel.
    if(NOT BLASIUS_SHARED OR NOT BLASIUS_BASELINE_LINK STREQUAL "shared"
       OR NOT BLASIUS_BASELINE_WIDTHS STREQUAL "both")
        message(FATAL_ERROR "blasius: a wheel needs BLASIUS_SHARED=ON, BLASIUS_BASELINE_LINK=shared "
                "and BLASIUS_BASELINE_WIDTHS=both (got '${BLASIUS_SHARED}', '${BLASIUS_BASELINE_LINK}', "
                "'${BLASIUS_BASELINE_WIDTHS}'). Other shapes are CMake builds, not wheels.")
    endif()
endif()

## CMake imports
include(FetchContent)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

## Compiler cache
#
# ccache, when installed, wraps every C and C++ compile, the nested OpenBLAS
# baseline build included (it is forwarded there). An explicit
# CMAKE_<LANG>_COMPILER_LAUNCHER wins; -DBLASIUS_CCACHE=OFF turns it off.
option(BLASIUS_CCACHE "Use ccache as the compiler launcher when it is installed" ON)
if(BLASIUS_CCACHE AND NOT CMAKE_C_COMPILER_LAUNCHER AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(BLASIUS_CCACHE_PROGRAM ccache)
    if(BLASIUS_CCACHE_PROGRAM)
        set(CMAKE_C_COMPILER_LAUNCHER ${BLASIUS_CCACHE_PROGRAM})
        set(CMAKE_CXX_COMPILER_LAUNCHER ${BLASIUS_CCACHE_PROGRAM})
    endif()
endif()

## Documentation comments
#
# Clang's -Wdocumentation checks each Doxygen block against the declaration it
# documents (a @param naming no parameter, a @return on a void function). The
# `clang` preset, and the presets that inherit it, turn it on; with gcc it is
# ignored. It reaches every target created after this point, so third-party
# code built here would be checked too; none is today. ccache can replay a
# compile whose preprocessed output (comments stripped) is unchanged, warnings
# and all, so check a comment edit with CCACHE_DISABLE=1.
option(BLASIUS_WARN_DOCUMENTATION "Compile with Clang's -Wdocumentation (docs/DEVELOPMENT.md#documentation-comments)" OFF)
if(BLASIUS_WARN_DOCUMENTATION)
    add_compile_options($<$<COMPILE_LANG_AND_ID:C,Clang,AppleClang>:-Wdocumentation>
                        $<$<COMPILE_LANG_AND_ID:CXX,Clang,AppleClang>:-Wdocumentation>)
endif()

## Language standard
#
# C++23 when the compiler supports it, else C++20 (the floor). Every BLASius
# translation unit is built with the one standard chosen here. The standard
# only makes std::expected possible: include/blasius/blasius_expected.hpp
# (included internally as src/utils/expected.hpp) decides from
# __cpp_lib_expected whether blasius::expected is std::expected or BLASius's
# own type (a C++23 compiler over an older standard library has no
# std::expected). Force a standard to test the other branch, e.g.
# -DBLASIUS_CXX_STANDARD=20 for BLASius's own type on a C++23 compiler.
set(BLASIUS_CXX_STANDARD "" CACHE STRING "C++ standard for BLASius: empty picks 23 when the compiler supports it, else 20; 20 or 23 forces one")
set_property(CACHE BLASIUS_CXX_STANDARD PROPERTY STRINGS "" 20 23)
if(BLASIUS_CXX_STANDARD STREQUAL "")
    if("cxx_std_23" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
        set(_blasius_cxx_std 23)
    else()
        set(_blasius_cxx_std 20)
    endif()
elseif(BLASIUS_CXX_STANDARD MATCHES "^(20|23)$")
    if(NOT "cxx_std_${BLASIUS_CXX_STANDARD}" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
        message(FATAL_ERROR "BLASIUS_CXX_STANDARD=${BLASIUS_CXX_STANDARD}: ${CMAKE_CXX_COMPILER_ID} "
                            "${CMAKE_CXX_COMPILER_VERSION} does not support C++${BLASIUS_CXX_STANDARD}")
    endif()
    set(_blasius_cxx_std ${BLASIUS_CXX_STANDARD})
else()
    message(FATAL_ERROR "BLASIUS_CXX_STANDARD must be empty (auto), 20 or 23, not '${BLASIUS_CXX_STANDARD}'")
endif()
set(CMAKE_CXX_STANDARD ${_blasius_cxx_std})
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Which blasius::expected this standard gives: the header's own test, compiled
# here (try_compile uses CMAKE_CXX_STANDARD). The result variable names the
# standard so a reconfigure with another standard probes again.
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_INCLUDES ${PROJECT_SOURCE_DIR}/src/utils ${PROJECT_SOURCE_DIR}/include)
set(CMAKE_REQUIRED_QUIET ON)
check_cxx_source_compiles([=[
#include "expected.hpp"
static_assert(BLASIUS_HAS_STD_EXPECTED == 1, "no std::expected with __cpp_lib_expected >= 202211L");
int main() { return blasius::expected<int, int>(0).and_then([](int v) { return blasius::expected<int, int>(v); }).value_or(1); }
]=] BLASIUS_STD_EXPECTED_CXX${_blasius_cxx_std})
unset(CMAKE_REQUIRED_INCLUDES)
unset(CMAKE_REQUIRED_QUIET)
if(BLASIUS_STD_EXPECTED_CXX${_blasius_cxx_std})
    set(BLASIUS_USES_STD_EXPECTED ON)
    message(STATUS "BLASius: C++${_blasius_cxx_std}; blasius::expected is std::expected")
else()
    set(BLASIUS_USES_STD_EXPECTED OFF)
    message(STATUS "BLASius: C++${_blasius_cxx_std}; blasius::expected is BLASius's own "
                   "(no std::expected with __cpp_lib_expected >= 202211L)")
endif()

## Development-only options are top-level only
#
# They assume a repository checkout (the tooling venv, writes to
# presets/generated/, find_package(Python3), a Catch2 fetch), so a parent that
# pulls BLASius in through add_subdirectory or FetchContent never gets them.
# Plain variables shadow the parent's cache entries (and option() then skips,
# CMP0077); the parent's cache is left alone. One Warning names any that the
# parent had turned on.
if(NOT PROJECT_IS_TOP_LEVEL)
    set(_blasius_ignored "")
    foreach(_opt IN ITEMS BLASIUS_TESTS BLASIUS_ENABLE_LINT BLASIUS_REGENERATE BLASIUS_WHEEL_TESTS
                          BLASIUS_ENABLE_FUZZ BLASIUS_ALLOC_MATRIX BLASIUS_LAPACK_TESTS
                          BLASIUS_BASELINE_TESTS)
        if(${_opt})
            list(APPEND _blasius_ignored ${_opt})
        endif()
        set(${_opt} OFF)
    endforeach()
    if(_blasius_ignored)
        list(JOIN _blasius_ignored ", " _blasius_ignored_text)
        message(WARNING "BLASius is a subproject: ignoring the development-only option(s) "
                "${_blasius_ignored_text} (they work in a top-level BLASius build only).")
    endif()
    unset(_blasius_ignored)
    unset(_blasius_ignored_text)
endif()

option(BLASIUS_TESTS "Build the blasius test suite" OFF)
option(BLASIUS_EXAMPLES "Build the examples/ programs" OFF)
option(BLASIUS_FORTRAN_ADAPTERS "Build the Adapters over a provider's Fortran-style BLAS/LAPACK (the LAPACKE Adapter, netlib LAPACKE over Fortran LAPACK, and the CBLAS Adapter, generated C++ over Fortran BLAS) into libblasius" ON)
# Pinned Adapter entries per index width, for lookups of Adapter-served LAPACKE
# routines (cmake/BlasiusAdapterPinSlots.cmake; 0-64, about 1.3 MB of code per
# slot). Compiled in is the default form in every build; runtime pin libraries
# (the `adapter_pin_libs` field) add slots after these. A program reads the value back at run
# time from blasius_get_build_info (`adapter_pin_slots`, beside the slots used
# and the cap of 64), which also tells a full pool from a build with none.
set(BLASIUS_ADAPTER_PIN_SLOTS 2 CACHE STRING
    "Pinned Adapter entry slots per index width for lookups of Adapter-served LAPACKE routines (0-64; 0 builds none)")
include(cmake/BlasiusAdapterPinSlots.cmake)
# Reference-LAPACK's C interfaces for the Adapters, fetched: sets blasius_ref_lapack_SOURCE_DIR.
# Without the Adapters only a copy you give is used, for the blasius_lp64 and blasius_ilp64 modules.
if(BLASIUS_FORTRAN_ADAPTERS OR BLASIUS_LAPACK_SRC)
    include(cmake/BlasiusRefLapack.cmake)
endif()
# The generated sources, in <build>/generated: BLASIUS_GENERATED_*. Needs Python.
include(cmake/BlasiusGeneratedSources.cmake)
# The exact-build check of a runtime pin library: the hash of the generated CBLAS and
# LAPACKE tables and dense signatures the per-slot source is compiled from, which libblasius and
# the pin library both carry.
include(cmake/BlasiusPinTableHash.cmake)
blasius_pin_table_hash(BLASIUS_PIN_TABLE_HASH)
# What blasius_get_build_info reports for this configuration, and whether it has
# a Shipped baseline to fall back to (TEST_SHIPPED_BASELINE), as compile
# definitions for the tests that check it (tests/capi, tests/cxx, src/mgr).
if(BLASIUS_FORTRAN_ADAPTERS)
    blasius_check_adapter_pin_slots("${BLASIUS_ADAPTER_PIN_SLOTS}")
    set(BLASIUS_BUILD_INFO_EXPECTED BUILD_INFO_LAPACKE_ADAPTER=1 BUILD_INFO_ADAPTER_PIN_SLOTS=${BLASIUS_ADAPTER_PIN_SLOTS})
else()
    message(STATUS "BLASIUS_ADAPTER_PIN_SLOTS is ignored: BLASIUS_FORTRAN_ADAPTERS=OFF builds no Adapter, so no pinned entries")
    set(BLASIUS_BUILD_INFO_EXPECTED BUILD_INFO_LAPACKE_ADAPTER=0 BUILD_INFO_ADAPTER_PIN_SLOTS=0)
endif()
if(BLASIUS_BASELINE_LINK STREQUAL "none")
    list(APPEND BLASIUS_BUILD_INFO_EXPECTED TEST_SHIPPED_BASELINE=0)
else()
    list(APPEND BLASIUS_BUILD_INFO_EXPECTED TEST_SHIPPED_BASELINE=1)
endif()
# Regenerate presets/generated/ from presets/providers.toml. Needs Python >= 3.11
# (found with find_package); a normal build uses the committed outputs.
option(BLASIUS_REGENERATE "Regenerate the committed provider presets and cells.json" OFF)

# libblasius is shared unless asked otherwise. This deliberately replaces
# BUILD_SHARED_LIBS: a parent project's setting never changes what BLASius is.
option(BLASIUS_SHARED "Build libblasius as a shared library" ON)

# install() rules, whether or not BLASius is top level. A shared libblasius built
# in place needs its library, <libdir>/blasius/ baseline and licences installed
# beside the Consumer; OFF registers no install() rule at all. Components:
#   BLASius_Runtime      libblasius, libblasius_override, the <libdir>/blasius/
#                        baseline files, the licence files; top level only: the drop-in
#                        libraries in <libdir>/blasius/dropin/
#   BLASius_Development  headers, lib/cmake/BLASius/, lib/pkgconfig/, libblasius_compat*.a, libblasius_fortran*.a, the
#                        Fortran modules' source, the registration .o files, the linker-name symlinks and shims;
#                        a static libblasius archive
option(BLASIUS_INSTALL "Register BLASius's install() rules (components BLASius_Runtime, BLASius_Development)" ON)

# The `preload` provider sources compiled in (named, global); see the module.
include(cmake/BlasiusPreloadSources.cmake)
blasius_preload_sources_option()

# libblasius_gpu, the experimental GPU Surface (ADR 0019): a library of its own that calls cuBLAS,
# opened at run time. CUDA has no macOS version, and nothing here is tested on Windows.
option(BLASIUS_GPU "Build libblasius_gpu, the experimental GPU library for NVIDIA cuBLAS (Linux only)" OFF)
if(BLASIUS_GPU AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(WARNING "BLASIUS_GPU is ignored: libblasius_gpu is for Linux only")
    set(BLASIUS_GPU OFF)
endif()

# The Python extension module, for the `blasius` wheel (pyproject.toml sets it,
# with BLASIUS_WHEEL_LAYOUT). Needs Python >= 3.12 and nanobind.
option(BLASIUS_PYTHON "Build the blasius Python extension module (nanobind)" OFF)

## Versioning (policy: ADR 0005)
#
# ELF SONAME libblasius.so.0.N, Mach-O install name @rpath/libblasius.0.N.dylib.
# While the major version is 0 the minor version is the ABI generation.
set(BLASIUS_SOVERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")

# The wheel layout: one real file per library, named by its SONAME
# (libblasius.so.0.N), no symlinks, and the linker name (`-lblasius`) a text
# shim beside it (cmake/BLASiusShims.cmake). The wheel build sets this. The CMake
# install keeps the real file plus symlinks.
option(BLASIUS_WHEEL_LAYOUT "Install libblasius and libblasius_override as one real file each plus linker-name shims, with no symlinks" OFF)
if(BLASIUS_WHEEL_LAYOUT AND BLASIUS_SHARED)
    # VERSION == SOVERSION makes the SONAME file the real one.
    set(BLASIUS_LIB_VERSION "${BLASIUS_SOVERSION}")
    set(BLASIUS_LIB_NAMELINK NAMELINK_SKIP)
else()
    set(BLASIUS_LIB_VERSION "${PROJECT_VERSION}")
    set(BLASIUS_LIB_NAMELINK "")
endif()
# The namelink arguments for install(TARGETS) of libblasius and
# libblasius_override. The symlink (-lblasius, -lblasius_override) is a
# development file; the wheel layout has none. Set here, before src/compat is
# added, because its install(TARGETS blasius_override) uses it.
if(BLASIUS_LIB_NAMELINK STREQUAL "")
    set(_blasius_namelink NAMELINK_COMPONENT BLASius_Development)
else()
    set(_blasius_namelink ${BLASIUS_LIB_NAMELINK})
endif()

## Testing set-up
if(BLASIUS_TESTS)

FetchContent_Declare(
        catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        v3.8.1
)

FetchContent_MakeAvailable(catch2)
list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/CMake)
list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)

include(CTest)
enable_testing()

# Every test that needs oneMKL reads this one variable, and is skipped when the file is absent.
set(BLASIUS_TEST_MKL_RT "${blasius_SOURCE_DIR}/examples/.venv/lib/libmkl_rt.so.3"
    CACHE FILEPATH "libmkl_rt for the tests with oneMKL (BLASIUS_MKL_RT overrides it at run time in the isolation tests)")

endif()

# Reference LAPACK test suite against the Shipped baseline (ext/baseline/lapack).
# Opt-in: needs a Fortran compiler as a tool. The `lapack` workflow preset sets it.
option(BLASIUS_LAPACK_TESTS "Gate the Shipped baseline with the reference LAPACK test suite" OFF)
if(BLASIUS_LAPACK_TESTS)
    enable_testing()
endif()

# The pytest command line of every Python test (cmake/Pytest.cmake).
if(BLASIUS_TESTS OR BLASIUS_WHEEL_TESTS OR BLASIUS_ENABLE_LINT)
    include(cmake/Pytest.cmake)
endif()

option(BLASIUS_ENABLE_LINT "Register lint CTest tests (label: lint)" OFF)
if(BLASIUS_ENABLE_LINT)
    include(CTest)
    enable_testing()
    include(cmake/Lint.cmake)
endif()


## Internal object library
#
# Every library source is added to blasius_objects by the src/ subdirectories.
# The exported `blasius` library below is assembled from these objects, and the
# tests link blasius_objects directly, so they reach internals (the C++
# management API, anonymous helpers) without those being exported. It is not
# installed and not part of the package.
add_library(blasius_objects OBJECT)
target_compile_features(blasius_objects PUBLIC cxx_std_20)
set_target_properties(blasius_objects PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
)
# The rest of this build's configuration reaches the C++ code as constants in a
# generated header, build_config.hpp (src/config/CMakeLists.txt);
# these two stay macros because the public C header blasius_export.h reads them.
target_compile_definitions(blasius_objects
        PUBLIC  BLASIUS_BUILDING
                $<$<NOT:$<BOOL:${BLASIUS_SHARED}>>:BLASIUS_STATIC>
)
target_include_directories(blasius_objects PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        "$<BUILD_INTERFACE:${BLASIUS_GENERATED_INCLUDE_DIRS};${BLASIUS_GENERATED_SOURCE_DIRS}>"
)
target_link_libraries(blasius_objects PUBLIC ${CMAKE_DL_LIBS})

# Threads::Threads, visible from here down: the embedded Shipped baseline
# links it (ext/baseline), as do tests in several directories.
find_package(Threads REQUIRED)

# BLASIUS_HAVE_FORTRAN_NAMES: whether this target has the Fortran entry points.
include(cmake/BlasiusFortranNames.cmake)

## Include all subdirectories
# BLASIUS_OPENBLAS_SRC, for the builds that fetch the pinned OpenBLAS: those that
# build the Shipped baseline, or run the LAPACK test suite in its source tree.
if(NOT BLASIUS_BASELINE_LINK STREQUAL "none" AND (NOT BLASIUS_BASELINE_DIR OR BLASIUS_LAPACK_TESTS))
    include(cmake/BlasiusOpenblasSource.cmake)
endif()
add_subdirectory(ext)
if(BLASIUS_TESTS)
    # Test allocator and allocator matrix (docs/ALLOCATOR_TESTING.md).
    add_subdirectory(tests/alloc)
endif()
add_subdirectory(src)
add_subdirectory(presets)

## The library
# Optional components (the LAPACKE Adapter) contribute their object files here.
get_property(BLASIUS_EXTRA_OBJECTS GLOBAL PROPERTY BLASIUS_EXTRA_OBJECTS)
if(BLASIUS_SHARED)
    add_library(blasius SHARED $<TARGET_OBJECTS:blasius_objects> ${BLASIUS_EXTRA_OBJECTS})
else()
    add_library(blasius STATIC $<TARGET_OBJECTS:blasius_objects> ${BLASIUS_EXTRA_OBJECTS})
    target_compile_definitions(blasius INTERFACE BLASIUS_STATIC)
    # A shared object that links this archive must not re-export BLASius
    # symbols. The objects are already compiled hidden (BLASIUS_API is empty
    # under BLASIUS_STATIC); on ELF the linker is told as well.
    # Mach-O has no archive-wide equivalent as a link option; its protection is
    # the compile-time hiding alone (the `-hidden-l` check is a macOS-only one).
    target_link_options(blasius INTERFACE
            "$<$<PLATFORM_ID:Linux,FreeBSD,NetBSD,OpenBSD>:LINKER:--exclude-libs,$<TARGET_FILE_NAME:BLASius::blasius>>")
endif()
if(BLASIUS_SHARED)
    # Hidden visibility alone still leaks libstdc++ template instantiations
    # (the headers mark them default), so the linker gets an export list too.
    if(APPLE)
        target_link_options(blasius PRIVATE
                "LINKER:-exported_symbols_list,${PROJECT_SOURCE_DIR}/cmake/blasius.exp")
    elseif(CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD|NetBSD|OpenBSD|SunOS")
        target_link_options(blasius PRIVATE
                "LINKER:--version-script=${PROJECT_SOURCE_DIR}/cmake/blasius.map")
    endif()
    set_property(TARGET blasius APPEND PROPERTY LINK_DEPENDS
            ${PROJECT_SOURCE_DIR}/cmake/blasius.map ${PROJECT_SOURCE_DIR}/cmake/blasius.exp)
endif()
add_library(BLASius::blasius ALIAS blasius)
target_link_libraries(blasius PRIVATE ${CMAKE_DL_LIBS})
# libblasius carries its own threads dependency. Before glibc 2.34 the pthread
# functions live in libpthread.so.0, and libstdc++ refers to them weakly: with
# no libpthread in the process, std::call_once throws on the first dispatched
# call. A weak reference does not keep a library under --as-needed (the default
# of several distributions' compilers), so the dependency is stated with that
# option off. A static libblasius passes the same item on to the Consumer's link.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_THREAD_LIBS_INIT)
    set(BLASIUS_THREADS_LINK_ITEM "-Wl,--push-state,--no-as-needed,-lpthread,--pop-state")
else()
    set(BLASIUS_THREADS_LINK_ITEM Threads::Threads)
endif()
target_link_libraries(blasius PRIVATE ${BLASIUS_THREADS_LINK_ITEM})
# What a C or Fortran link lacks for a static libblasius, which is C++. CMake adds the
# C++ runtime only where the project has C++ enabled; blasius.pc names it too.
set(BLASIUS_CXX_RUNTIME ${CMAKE_CXX_IMPLICIT_LINK_LIBRARIES})
if(CMAKE_C_IMPLICIT_LINK_LIBRARIES)
    list(REMOVE_ITEM BLASIUS_CXX_RUNTIME ${CMAKE_C_IMPLICIT_LINK_LIBRARIES})
endif()
# GCC's own runtime, under each name CMake records: every compiler driver links it.
list(FILTER BLASIUS_CXX_RUNTIME EXCLUDE REGEX "_asneeded$|^(c|gcc|gcc_s)$")
if(NOT BLASIUS_SHARED)
    foreach(_lib IN LISTS BLASIUS_CXX_RUNTIME)
        target_link_libraries(blasius INTERFACE "$<$<NOT:$<LINK_LANGUAGE:CXX>>:${_lib}>")
    endforeach()
endif()
# What optional components' objects need at link time (the embedded Shipped
# baseline: libm, threads). A static libblasius carries them to the Consumer.
get_property(BLASIUS_EXTRA_LINK_LIBRARIES GLOBAL PROPERTY BLASIUS_EXTRA_LINK_LIBRARIES)
if(BLASIUS_EXTRA_LINK_LIBRARIES)
    target_link_libraries(blasius PRIVATE ${BLASIUS_EXTRA_LINK_LIBRARIES})
endif()
target_include_directories(blasius PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        "$<BUILD_INTERFACE:${BLASIUS_GENERATED_INCLUDE_DIRS}>"
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
set_target_properties(blasius PROPERTIES
        EXPORT_NAME blasius
        VERSION ${BLASIUS_LIB_VERSION}
        SOVERSION ${BLASIUS_SOVERSION}
        MACHO_CURRENT_VERSION ${PROJECT_VERSION}
        MACHO_COMPATIBILITY_VERSION ${BLASIUS_SOVERSION}.0
)

## The standard-name artifacts (compat, compat64, override; ADR 0002; fortran, fortran64; ADR 0014)
add_subdirectory(src/compat)

## Prebuilt registration objects for static link (ADR 0003): BLASius::static_<preset>_<width>
add_subdirectory(src/registration)

## The GPU library
if(BLASIUS_GPU)
    add_subdirectory(src/gpu)
endif()

## The `blasius` command: `info` reports providers and settings, `bench` ranks the providers (ADR 0007)
option(BLASIUS_COMMAND "Build and install the blasius command" ON)
if(BLASIUS_COMMAND)
    add_subdirectory(src/command)
endif()

# Linker-name shims for `-lblasius` and `-lblasius_override` (the wheel layout's
# libblasius.so / libblasius.tbd), built and checked always, installed under
# BLASIUS_WHEEL_LAYOUT.
include(cmake/BLASiusShims.cmake)

option(BLASIUS_CHECK_NAMES "Fail shared objects that reference standard CBLAS/LAPACKE names but link neither BLASius::compat nor BLASius::override" ON)
# blasius_check_names() and its automatic enabling for targets that link BLASius::blasius.
include(cmake/BLASiusCheckNames.cmake)

if(BLASIUS_SHARED)
    # The build tree gets the install layout's <libdir>/blasius/ baseline files,
    # so libblasius finds its Shipped baseline without an install step.
    blasius_stage_baseline(blasius)
endif()

# The public C headers' generators: the reflection program, `regen_c_headers`, and the test
# that both paths agree.
include(cmake/CHeaders.cmake)

if(BLASIUS_TESTS)
    add_subdirectory(tests)
endif()

# The wheels, the sdist and the fake Consumer wheel (label `wheels`, the
# `wheels` workflow preset): manylinux_2_28 container builds through
# cibuildwheel. Off by default; wheels.config (label package) runs with the tests.
option(BLASIUS_WHEEL_TESTS "Register the wheel and sdist tests (label wheels; needs docker)" OFF)
if(BLASIUS_TESTS OR BLASIUS_WHEEL_TESTS)
    enable_testing()
    add_subdirectory(tests/wheels)
endif()

if(BLASIUS_EXAMPLES)
    add_subdirectory(examples)
endif()

# blasius_wheel_rpath(), also for projects that add BLASius as a subdirectory.
include(cmake/BLASiusWheelRpath.cmake)

# blasius_add_fortran_modules(), likewise; an installed package sets the property to its own copy.
include(cmake/BlasiusAddFortranModules.cmake)
set_property(GLOBAL PROPERTY BLASIUS_FORTRAN_MODULE_DIR ${BLASIUS_GENERATED_DIR}/src/fortran/generated)

# The `blasius` Python extension module (nanobind) and the package's generated
# files. pyproject.toml turns it on for the wheel build.
if(BLASIUS_PYTHON)
    add_subdirectory(python)
endif()

## Install / export
# The wheel layout skips the namelink symlink (BLASIUS_LIB_NAMELINK); the
# -lblasius shim takes its name. Without the skip, the symlink lands first and
# install(FILES) of the shim can judge it "Up-to-date" (same timestamp as the
# library it points at) and leave the symlink in place.
if(NOT BLASIUS_INSTALL)
    message(STATUS "BLASius: BLASIUS_INSTALL=OFF, no install() rules")
endif()

if(BLASIUS_INSTALL)
install(TARGETS blasius
        EXPORT BLASiusTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT BLASius_Runtime
                ${_blasius_namelink}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT BLASius_Development
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT BLASius_Runtime
)

blasius_install_shims()

# Public C API + generated function tables, and the header-only C++20 wrapper
# (blasius.hpp, blasius_expected.hpp and its generated overload table).
install(FILES
        include/blasius/blasius.h
        include/blasius/blasius.hpp
        include/blasius/blasius_config.h
        include/blasius/blasius_expected.hpp
        include/blasius/blasius_export.h
        include/blasius/blasius_int.h
        ${BLASIUS_GENERATED_DIR}/include/blasius/blasius_int64_overloads.inc
        include/blasius/blasius_lapack_info.h
        ${BLASIUS_GENERATED_DIR}/include/blasius/blasius_name_macros.h
        include/blasius/blasius_provider_spec.h
        include/blasius/blasius_runtime.h
        include/blasius/blasius_sparse.h
        include/blasius/blasius_status.h
        include/blasius/blasius_types.h
        include/blasius/blasius_width.h
        ${BLASIUS_GENERATED_DIR}/include/blasius/redirect.h
        include/blasius/register_provider.h
        ${BLASIUS_GENERATED_DIR}/include/blasius/cblas_functions.inc
        include/blasius/fortran_functions.inc
        ${BLASIUS_GENERATED_DIR}/include/blasius/lapacke_functions.inc
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/blasius
        COMPONENT BLASius_Development
)
# The C++ definitions of the C API: under C++ each generated C header above
# includes its abi/ header, and blasius.hpp uses the enums.
install(DIRECTORY include/blasius/abi/
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/blasius/abi
        COMPONENT BLASius_Development
        FILES_MATCHING PATTERN "*.hpp"
        PATTERN "gpu.hpp" EXCLUDE # installed with libblasius_gpu (src/gpu)
)
endif()

# Licence files under share/licenses/blasius/, and the licensing tests.
include(cmake/Licensing.cmake)

# The documentation site: the `blasius_docs` target and the docs.build test.
include(cmake/Docs.cmake)

set(BLASIUS_CMAKE_INSTALL_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/BLASius)

if(BLASIUS_INSTALL)
install(EXPORT BLASiusTargets
        FILE BLASiusTargets.cmake
        NAMESPACE BLASius::
        DESTINATION ${BLASIUS_CMAKE_INSTALL_DIR}
        COMPONENT BLASius_Development
)

# The pin library sources (blasius_add_adapter_pin_library): installed only with the Adapter.
set(BLASIUS_PIN_SOURCE_DIR ${CMAKE_INSTALL_DATADIR}/blasius/pin_library)
# The Fortran modules' source (blasius_add_fortran_modules): the ones for the Fortran names only
# where libblasius has the names, and Reference-LAPACK was there to generate them from.
set(BLASIUS_FORTRAN_DIR ${CMAKE_INSTALL_DATADIR}/blasius/fortran)
set(_blasius_fortran_modules blasius_config blasius)
if(BLASIUS_HAVE_FORTRAN_NAMES AND BLASIUS_HAVE_FORTRAN_NAME_MODULES)
    list(APPEND _blasius_fortran_modules blasius_lp64 blasius_ilp64)
endif()
list(TRANSFORM _blasius_fortran_modules PREPEND ${BLASIUS_GENERATED_DIR}/src/fortran/generated/)
list(TRANSFORM _blasius_fortran_modules APPEND .f90)
install(FILES ${_blasius_fortran_modules} DESTINATION ${BLASIUS_FORTRAN_DIR} COMPONENT BLASius_Development)
get_property(BLASIUS_REFUSED_REGISTRATION_TARGETS GLOBAL PROPERTY BLASIUS_REFUSED_REGISTRATION_TARGETS)
configure_package_config_file(cmake/BLASiusConfig.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/BLASiusConfig.cmake
        INSTALL_DESTINATION ${BLASIUS_CMAKE_INSTALL_DIR}
        PATH_VARS BLASIUS_PIN_SOURCE_DIR BLASIUS_FORTRAN_DIR
)
write_basic_package_version_file(
        ${CMAKE_CURRENT_BINARY_DIR}/BLASiusConfigVersion.cmake
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMinorVersion
)
install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/BLASiusConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/BLASiusConfigVersion.cmake
        # blasius_check_names(), its post-link script, and the objcopy map
        # (`objcopy --redefine-syms`) that moves a compiled stock-header object
        # onto the prefixed names. They sit together: the module finds the others
        # next to itself.
        cmake/BLASiusCheckNames.cmake
        cmake/BLASiusCheckNamesRun.cmake
        ${BLASIUS_GENERATED_DIR}/cmake/blasius-redirect.syms
        # blasius_wheel_rpath(), for Consumer wheels (ADR 0005).
        cmake/BLASiusWheelRpath.cmake
        # blasius_add_adapter_pin_library() and the table hash it compiles in.
        cmake/BlasiusAddAdapterPinLibrary.cmake
        cmake/BlasiusPinTableHash.cmake
        # blasius_add_fortran_modules(), over the module sources installed above.
        cmake/BlasiusAddFortranModules.cmake
        DESTINATION ${BLASIUS_CMAKE_INSTALL_DIR}
        COMPONENT BLASius_Development
)
# <libdir>/pkgconfig/blasius{,-compat,-compat64,-fortran,-fortran64,-override}.pc, for meson, autotools and Makefiles.
include(cmake/BLASiusPkgConfig.cmake)
blasius_install_pkgconfig()
if(BLASIUS_FORTRAN_ADAPTERS)
    # What blasius_add_adapter_pin_library compiles: the per-slot source and the private headers it
    # includes, flat in one directory so their quoted includes resolve. The generated tables
    # (CBLAS and LAPACKE) it expands come with the public headers above.
    install(FILES
            src/mgr/pin_library.cpp
            src/mgr/pin_library_abi.h
            # Configured per pin library with the version and table hash.
            src/mgr/pin_library_build.hpp.in
            src/mgr/lapacke_pinned.hpp
            src/mgr/lapacke_pinned_slot.hpp
            src/mgr/routine_index.hpp
            src/utils/compiler.hpp
            src/lapacke_adapter/lapacke_adapter.hpp
            src/config/provider_config.hpp
            src/config/fortran_mangling.hpp
            presets/generated/provider_presets.hpp
            DESTINATION ${BLASIUS_PIN_SOURCE_DIR}
            COMPONENT BLASius_Development
    )
    # routine_index.hpp's generated routine tables and lapacke_pinned_slot.hpp's
    # generated signatures, in the generated/ subdirectory their quoted includes name.
    install(FILES ${BLASIUS_GENERATED_DIR}/src/mgr/generated/dense_routines.hpp
                  ${BLASIUS_GENERATED_DIR}/src/mgr/generated/dense_signatures.hpp
                  src/mgr/generated/fortran_routines.hpp
            DESTINATION ${BLASIUS_PIN_SOURCE_DIR}/generated
            COMPONENT BLASius_Development
    )
endif()
endif()

## blasius bench at install (ADR 0007)
#
# Opt-in: `cmake --install` ends by running the installed
# `blasius bench --write`, so <prefix>/etc/blasius/blasius.toml gets a ranked `auto`
# configuration. Last on purpose: it needs every other file installed. Skipped
# with a Warning when cross-compiling or staging with DESTDIR
# (cmake/BLASiusBenchInstall.cmake). A wheel never runs it: what a wheel build
# installs is packed and shipped to other machines.
option(BLASIUS_BENCH_ON_INSTALL "Run blasius bench --write during cmake --install" OFF)
set(BLASIUS_BENCH_INSTALL_ARGS "" CACHE STRING
    "Extra blasius bench arguments for BLASIUS_BENCH_ON_INSTALL (a CMake list, e.g. --budget;20)")
if(BLASIUS_BENCH_ON_INSTALL)
    if(SKBUILD)
        message(WARNING "BLASIUS_BENCH_ON_INSTALL is ignored in a wheel build: the wheel installs on other machines. "
                "Run `blasius bench --write` after `pip install`.")
    elseif(NOT BLASIUS_COMMAND OR NOT BLASIUS_INSTALL)
        message(WARNING "BLASIUS_BENCH_ON_INSTALL needs BLASIUS_COMMAND=ON and BLASIUS_INSTALL=ON; ignored")
    else()
        include(cmake/BLASiusBenchInstall.cmake)
        blasius_bench_install_hook(PROGRAM ${CMAKE_INSTALL_BINDIR}/blasius COMPONENT BLASius_Runtime
                                   ARGS ${BLASIUS_BENCH_INSTALL_ARGS})
    endif()
endif()

# libblasius links thousands of objects. In a parent project their names come close to the 1 MiB that macOS
# allows for a command and its environment, so there the linker reads them from a file. At the end of this
# file, so that it holds for this folder only: Apple's ar, used in the others, cannot read such a file.
if(APPLE AND BLASIUS_SHARED)
    set(CMAKE_NINJA_FORCE_RESPONSE_FILE ON)
    set(CMAKE_CXX_USE_RESPONSE_FILE_FOR_OBJECTS ON)
endif()

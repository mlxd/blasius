# SPDX-License-Identifier: Apache-2.0
target_include_directories(blasius_objects PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    # Generated provider facts (presets/): the isolation hooks on ProviderConfig.
    $<BUILD_INTERFACE:${blasius_SOURCE_DIR}/presets/generated>
    # shipped_baseline_build.hpp and build_config.hpp (below).
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
)

# Text layer of configuration: the provider spec grammar and the blasius.toml
# subset. Pure functions with no dependency on dispatch. Not linked into
# blasius_config (an installed INTERFACE target) until the resolver consumes it.
add_library(blasius_spec STATIC provider_spec.cpp blasius_toml.cpp)
set_target_properties(blasius_spec PROPERTIES POSITION_INDEPENDENT_CODE ON)
# The C layer of the spec lives in the public headers (include/blasius/);
# blasius::expected in src/utils.
target_include_directories(blasius_spec PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src/utils>)
target_compile_features(blasius_spec PUBLIC cxx_std_20)

# The Shipped baseline's threading variant and OpenMP runtime family, as
# ext/baseline built (or found recorded in) it (BLASIUS_BASELINE_THREADING_BUILT,
# BLASIUS_BASELINE_OPENMP_FAMILY): shipped_baseline_build.hpp.
# Without a baseline the values describe nothing and are
# never read.
set(_sbb_threading "${BLASIUS_BASELINE_THREADING_BUILT}")
if(NOT _sbb_threading)
    set(_sbb_threading pthreads)
endif()
set(_sbb_family "${BLASIUS_BASELINE_OPENMP_FAMILY}")
if(NOT _sbb_family)
    set(_sbb_family none)
endif()
string(SUBSTRING "${_sbb_family}" 0 1 _sbb_first)
string(SUBSTRING "${_sbb_family}" 1 -1 _sbb_rest)
string(TOUPPER "${_sbb_first}" _sbb_first)
set(_sbb_family "${_sbb_first}${_sbb_rest}")
configure_file(shipped_baseline_build.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/shipped_baseline_build.hpp @ONLY)

# The configuration resolver: every source merged into one
# configuration per Slot, with provenance. Library code only; dispatch does not
# call it yet.
# shipped_baseline_build.cpp, the one source that includes
# shipped_baseline_build.hpp (tests aside), goes with it into the resolver and
# libblasius.
set(BLASIUS_RESOLVER_SOURCES resolver.cpp resolver_sources.cpp resolver_explain.cpp shipped_baseline_build.cpp)
add_library(blasius_resolver STATIC ${BLASIUS_RESOLVER_SOURCES})
set_target_properties(blasius_resolver PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(blasius_resolver
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    PRIVATE ${PROJECT_SOURCE_DIR}/src/utils)
target_link_libraries(blasius_resolver PUBLIC blasius_spec blasius_presets)
target_compile_features(blasius_resolver PUBLIC cxx_std_20)

# Best-available search order (ADR 0007). Unset (the default,
# and every published build) keeps the compiled-in table. -DBLASIUS_AUTO_ORDER=
# <words> (comma- or semicolon-separated provider words) replaces this build's
# platform row; an empty value empties it, so `auto` resolves to the Baseline
# provider. -UBLASIUS_AUTO_ORDER goes back to the table. A run-time `auto_order`
# beats both. It reaches resolver.cpp as build_config.hpp's kAutoOrderOverride.
set(_bc_auto_order "std::nullopt")
if(DEFINED BLASIUS_AUTO_ORDER)
    string(REPLACE ";" "," _auto_order "${BLASIUS_AUTO_ORDER}")
    string(REPLACE " " "" _auto_order "${_auto_order}")
    string(REPLACE "," ";" _auto_words "${_auto_order}")
    foreach(_w IN LISTS _auto_words)
        # A provider word as the spec grammar has it (blasius_provider_spec.h); not `auto`.
        if(NOT _w MATCHES "^[A-Za-z_][A-Za-z0-9_.+@-]*$" OR _w STREQUAL "auto")
            message(FATAL_ERROR "BLASIUS_AUTO_ORDER: '${_w}' is not a provider word (comma-separated words, not auto)")
        endif()
    endforeach()
    list(JOIN _auto_words "," _auto_order)
    message(STATUS "BLASius: Best-available search order for this platform: '${_auto_order}' (BLASIUS_AUTO_ORDER)")
    # The words are checked above, so they need no escaping in a string literal.
    set(_bc_auto_order "std::string_view{\"${_auto_order}\"}")
endif()

# Where this build looks for blasius.toml when BLASIUS_CONFIG and code name no other file. Empty (the
# default): <directory of libblasius>/../etc/blasius. A directory given here replaces that one, for
# whoever builds or packages BLASius: -DBLASIUS_CONFIG_DIR=/etc/blasius.
set(BLASIUS_CONFIG_DIR "" CACHE STRING
    "The absolute directory this build reads blasius.toml from; empty: <directory of libblasius>/../etc/blasius")
set(_bc_config_dir "std::nullopt")
if(NOT BLASIUS_CONFIG_DIR STREQUAL "")
    if(NOT IS_ABSOLUTE "${BLASIUS_CONFIG_DIR}")
        message(FATAL_ERROR "BLASIUS_CONFIG_DIR: '${BLASIUS_CONFIG_DIR}' is not an absolute path. "
                            "A user's own file, in the home directory say, is chosen at run time with BLASIUS_CONFIG=<file>")
    endif()
    string(REGEX REPLACE "/+$" "" _dir "${BLASIUS_CONFIG_DIR}")
    # A raw string literal, as for the baseline's directory below.
    set(_bc_config_dir "std::string_view{R\"blasius_dir(${_dir})blasius_dir\"}")
    message(STATUS "BLASius: configuration file: ${_dir}/blasius.toml (BLASIUS_CONFIG_DIR)")
endif()

# This build's configuration as C++ constants: build_config.hpp,
# read with `if constexpr` where `-D` macros and `#ifdef` used to be. The values
# come from the top-level options and from what ext/ defined before src/ was added.
if(BLASIUS_FORTRAN_ADAPTERS)
    set(_bc_adapter_pin_slots ${BLASIUS_ADAPTER_PIN_SLOTS})
else()
    set(_bc_adapter_pin_slots 0)
endif()
# The Shipped baseline per width: shared (blasius_openblas_<width>), embedded
# (blasius_embedded_baseline_<width>, ADR 0003), or none (BLASIUS_BASELINE_LINK=none).
foreach(_width IN ITEMS lp64 ilp64)
    set(_bc_shipped_${_width} false)
    set(_bc_embedded_${_width} false)
    if(TARGET blasius_openblas_${_width})
        set(_bc_shipped_${_width} true)
    elseif(TARGET blasius_embedded_baseline_${_width})
        set(_bc_shipped_${_width} true)
        set(_bc_embedded_${_width} true)
    endif()
endforeach()
# A static libblasius has no file to locate the baseline from; the build was
# given its directory (the configure step rejects a static build without one).
# A raw string literal, since a path may hold quotes or backslashes.
set(_bc_baseline_dir "std::nullopt")
if(NOT BLASIUS_SHARED AND BLASIUS_BASELINE_DIR AND TARGET blasius_openblas_lp64)
    set(_bc_baseline_dir "std::string_view{R\"blasius_dir(${BLASIUS_BASELINE_DIR})blasius_dir\"}")
endif()
# The `preload` provider sources compiled in (cmake/BlasiusPreloadSources.cmake).
set(_bc_preload_named false)
set(_bc_preload_global false)
if("named" IN_LIST BLASIUS_PRELOAD_SOURCES)
    set(_bc_preload_named true)
endif()
if("global" IN_LIST BLASIUS_PRELOAD_SOURCES)
    set(_bc_preload_global true)
endif()
if(BLASIUS_SHARED)
    set(_bc_static false)
else()
    set(_bc_static true)
endif()
configure_file(build_config.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/build_config.hpp @ONLY)

# The sources here that include a generated header find it, in every target
# that compiles them (blasius_objects has the directory already).
set_source_files_properties(shipped_baseline_build.cpp resolver.cpp PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_CURRENT_BINARY_DIR})

# Dispatch resolves every Slot through the resolver, so the
# library carries the text layer and the resolver too.
target_sources(blasius_objects PRIVATE provider_spec.cpp blasius_toml.cpp ${BLASIUS_RESOLVER_SOURCES})

option(BLASIUS_ENABLE_FUZZ "Build the libFuzzer targets (needs clang)" OFF)

if(BLASIUS_TESTS)
    # Resolver tests.
    add_executable(blasius_resolver_tests test_resolver.cpp)
    target_link_libraries(blasius_resolver_tests PRIVATE blasius_resolver Catch2::Catch2WithMain)
    target_compile_definitions(blasius_resolver_tests PRIVATE
        BLASIUS_RESOLVER_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/golden")
    # shipped_baseline_build.hpp: the explain golden file states the pthreads
    # Shipped baseline, and the test puts in the family this build linked.
    target_include_directories(blasius_resolver_tests PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
    if(DEFINED BLASIUS_AUTO_ORDER)
        # What build_auto_order() must return in this build.
        target_compile_definitions(blasius_resolver_tests PRIVATE "BLASIUS_TEST_EXPECT_AUTO_ORDER=\"${_auto_order}\"")
    endif()
    include(Catch)
    catch_discover_tests(blasius_resolver_tests)

    # secure_getenv: a test-local definition stands in for a setuid process.
    add_executable(blasius_resolver_secure_tests test_resolver_secure.cpp)
    target_link_libraries(blasius_resolver_secure_tests PRIVATE blasius_resolver Catch2::Catch2WithMain)
    target_compile_definitions(blasius_resolver_secure_tests PRIVATE
        BLASIUS_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    catch_discover_tests(blasius_resolver_secure_tests)

    # No source of the resolver may read the environment except through secure_env.
    set(_resolver_srcs "")
    foreach(_s IN LISTS BLASIUS_RESOLVER_SOURCES)
        list(APPEND _resolver_srcs "${CMAKE_CURRENT_SOURCE_DIR}/${_s}")
    endforeach()
    list(JOIN _resolver_srcs "|" _resolver_srcs_arg)
    add_test(NAME resolver_no_plain_getenv
        COMMAND ${CMAKE_COMMAND} "-DSOURCES=${_resolver_srcs_arg}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_no_plain_getenv.cmake)

    # Nothing in the library outside the resolver reads the environment:
    # every library source under src/, tests excluded.
    file(GLOB_RECURSE _lib_srcs CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/src/*.cpp" "${PROJECT_SOURCE_DIR}/src/*.hpp"
        "${PROJECT_SOURCE_DIR}/src/*.c" "${PROJECT_SOURCE_DIR}/src/*.h")
    list(FILTER _lib_srcs EXCLUDE REGEX "/(test_|stress_|fuzz_|bench_|toml_dump)[^/]*$|/tests/|/resolver[^/]*\\.cpp$")
    list(JOIN _lib_srcs "|" _lib_srcs_arg)
    add_test(NAME library_no_getenv_outside_resolver
        COMMAND ${CMAKE_COMMAND} "-DSOURCES=${_lib_srcs_arg}" -DSTRICT=ON
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_no_plain_getenv.cmake)

    # Thread-safety stress under ThreadSanitizer: the resolver sources are
    # compiled into the executable with -fsanitize=thread. A race is a failure.
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_FLAGS "-fsanitize=thread")
    set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=thread")
    check_cxx_source_compiles("int main() { return 0; }" BLASIUS_HAVE_TSAN)
    unset(CMAKE_REQUIRED_FLAGS)
    unset(CMAKE_REQUIRED_LINK_OPTIONS)
    if(BLASIUS_HAVE_TSAN)
        add_executable(blasius_resolver_stress stress_resolver.cpp ${BLASIUS_RESOLVER_SOURCES}
                       provider_spec.cpp blasius_toml.cpp)
        target_include_directories(blasius_resolver_stress PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src/utils
            ${PROJECT_SOURCE_DIR}/presets/generated ${PROJECT_SOURCE_DIR}/include)
        target_compile_features(blasius_resolver_stress PRIVATE cxx_std_20)
        target_compile_options(blasius_resolver_stress PRIVATE -g -O1 -fsanitize=thread)
        target_link_options(blasius_resolver_stress PRIVATE -fsanitize=thread)
        find_package(Threads REQUIRED)
        target_link_libraries(blasius_resolver_stress PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
        add_test(NAME resolver_tsan_stress COMMAND blasius_resolver_stress)
        set_tests_properties(resolver_tsan_stress PROPERTIES
            ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1:exitcode=66" TIMEOUT 300)
    else()
        message(STATUS "blasius_config: -fsanitize=thread unavailable; resolver_tsan_stress not registered")
    endif()

    add_executable(blasius_spec_tests test_provider_spec.cpp test_blasius_toml.cpp)
    target_link_libraries(blasius_spec_tests PRIVATE blasius_spec Catch2::Catch2WithMain)
    target_compile_definitions(blasius_spec_tests PRIVATE
        BLASIUS_SPEC_CORPUS="${CMAKE_CURRENT_SOURCE_DIR}/corpus/provider_spec.corpus")
    include(Catch)
    catch_discover_tests(blasius_spec_tests)

    # The C header and C layer, called from a C translation unit.
    add_executable(blasius_spec_c_test test_provider_spec_c.c)
    target_link_libraries(blasius_spec_c_test PRIVATE blasius_spec)
    set_target_properties(blasius_spec_c_test PROPERTIES LINKER_LANGUAGE CXX)
    add_test(NAME spec_c_layer COMMAND blasius_spec_c_test)

    # The same sources compiled without exception support.
    add_executable(blasius_spec_noexcept_test
        test_noexcept.cpp provider_spec.cpp blasius_toml.cpp)
    target_include_directories(blasius_spec_noexcept_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/include
        ${PROJECT_SOURCE_DIR}/src/utils)
    target_compile_features(blasius_spec_noexcept_test PRIVATE cxx_std_20)
    target_compile_options(blasius_spec_noexcept_test PRIVATE -fno-exceptions)
    add_test(NAME spec_no_exceptions COMMAND blasius_spec_noexcept_test)

    # Differential test of the blasius.toml reader against Python's tomllib (pytest,
    # cmake/Pytest.cmake).
    add_executable(blasius_toml_dump toml_dump.cpp)
    target_link_libraries(blasius_toml_dump PRIVATE blasius_spec)
    blasius_add_pytest(toml_differential ${CMAKE_CURRENT_SOURCE_DIR}/toml_differential.py
                       --dump $<TARGET_FILE:blasius_toml_dump>
                       --corpus ${CMAKE_CURRENT_SOURCE_DIR}/corpus/toml
                       --mutants 3000
                       --work ${CMAKE_CURRENT_BINARY_DIR}/toml_mutants)
endif()

if(BLASIUS_ENABLE_FUZZ)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "BLASIUS_ENABLE_FUZZ needs clang (libFuzzer); configure with -DCMAKE_CXX_COMPILER=clang++")
    endif()
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    # Instrument the library under test as well as the harness.
    add_executable(fuzz_spec_toml fuzz_spec_toml.cpp provider_spec.cpp blasius_toml.cpp)
    target_include_directories(fuzz_spec_toml PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/include
        ${PROJECT_SOURCE_DIR}/src/utils)
    target_compile_features(fuzz_spec_toml PRIVATE cxx_std_20)
    target_compile_options(fuzz_spec_toml PRIVATE -g -O1 -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined)
    target_link_options(fuzz_spec_toml PRIVATE -fsanitize=fuzzer,address,undefined)
    # `cmake --build <dir> --target fuzz_spec_toml_run` fuzzes for 60 s from the seed corpora.
    add_custom_target(fuzz_spec_toml_run
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/fuzz_corpus
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/make_fuzz_seeds.py
                ${CMAKE_CURRENT_SOURCE_DIR}/corpus ${CMAKE_CURRENT_BINARY_DIR}/fuzz_seeds
        COMMAND $<TARGET_FILE:fuzz_spec_toml> -max_total_time=60 -timeout=5
                ${CMAKE_CURRENT_BINARY_DIR}/fuzz_corpus ${CMAKE_CURRENT_BINARY_DIR}/fuzz_seeds
        DEPENDS fuzz_spec_toml
        USES_TERMINAL)
endif()

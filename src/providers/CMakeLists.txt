# SPDX-License-Identifier: Apache-2.0
target_sources(blasius_objects PRIVATE discovery.cpp library_registry.cpp registry.cpp static_registry.cpp)
target_include_directories(blasius_objects PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

# What the Shipped baseline offers this build, per width (shared, embedded or
# none), reaches registry.cpp as constants in build_config.hpp
# (src/config/CMakeLists.txt).

if(BLASIUS_TESTS)
    include(Catch)
    # One-word provider discovery over a fake filesystem root and environment,
    # `ctest -L discovery`. The executable defines its own
    # secure_getenv to stand in for a setuid process.
    add_executable(blasius_discovery_tests test_discovery.cpp)
    target_link_libraries(blasius_discovery_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    # blasius_private_set_discovery_dir, the private C entry point the Python package uses.
    target_include_directories(blasius_discovery_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/capi)
    target_compile_definitions(blasius_discovery_tests PRIVATE BLASIUS_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    catch_discover_tests(blasius_discovery_tests PROPERTIES LABELS discovery)
endif()

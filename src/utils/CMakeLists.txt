# SPDX-License-Identifier: Apache-2.0
target_include_directories(blasius_objects PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

if(BLASIUS_TESTS)
    include(Catch)
    # blasius::expected (expected.hpp, which includes the public
    # include/blasius/blasius_expected.hpp) at the project's standard. The
    # static assert ties the header's choice to the configure-time probe.
    add_executable(blasius_expected_tests test_expected.cpp)
    target_include_directories(blasius_expected_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/include)
    target_link_libraries(blasius_expected_tests PRIVATE Catch2::Catch2WithMain)
    target_compile_definitions(blasius_expected_tests PRIVATE
        BLASIUS_TEST_EXPECT_STD_EXPECTED=$<BOOL:${BLASIUS_USES_STD_EXPECTED}>)
    catch_discover_tests(blasius_expected_tests TEST_PREFIX "expected_cxx${CMAKE_CXX_STANDARD}: ")

    # The same assertions against BLASius's own type, which C++20 always
    # selects, when the project builds as C++23 (as a Consumer of the header-only
    # C++ wrapper may choose a different standard from the library). Test code
    # only: every library translation unit keeps the project's standard.
    if(CMAKE_CXX_STANDARD GREATER 20)
        add_executable(blasius_expected_tests_cxx20 test_expected.cpp)
        target_include_directories(blasius_expected_tests_cxx20 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/include)
        target_link_libraries(blasius_expected_tests_cxx20 PRIVATE Catch2::Catch2WithMain)
        set_target_properties(blasius_expected_tests_cxx20 PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
        target_compile_definitions(blasius_expected_tests_cxx20 PRIVATE BLASIUS_TEST_EXPECT_STD_EXPECTED=0)
        catch_discover_tests(blasius_expected_tests_cxx20 TEST_PREFIX "expected_cxx20: ")
    endif()
endif()

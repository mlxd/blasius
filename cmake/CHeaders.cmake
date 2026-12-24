# SPDX-License-Identifier: Apache-2.0
#
# The public C headers are generated from the C++ declarations in include/blasius/abi/
# by two interchangeable paths that print the same bytes:
#
#   - reflection: tools/gen_c_headers.cpp, a C++26 program built here when the compiler
#     supports static reflection (GCC 16 with -freflection; clang 23 does not yet);
#   - libclang:   tools/gen_c_headers.py, run with the repo .venv's Python (libclang and
#     clang-format are pinned there).
#
# A normal build uses the committed headers. BLASius itself is C++20 or
# C++23; only a build with BLASIUS_TESTS looks for C++26. This file adds
#
#   - the `regen_c_headers` target: reflection when this build has it, libclang otherwise;
#   - the `codegen.c_headers_paths_agree` test, when both paths are available: both must
#     print byte-identical headers.
#
# lint.codegen (cmake/Lint.cmake, tools/ci/check_codegen.py) checks the committed headers
# against a fresh libclang regeneration.

set(BLASIUS_VENV "$ENV{BLASIUS_VENV}" CACHE PATH
    "Tooling venv holding clang-format, clang-tidy, reuse and libclang (default: <source>/.venv)")
if(NOT BLASIUS_VENV)
    set(BLASIUS_VENV "${PROJECT_SOURCE_DIR}/.venv" CACHE PATH "" FORCE)
endif()
set(_blasius_venv_python "${BLASIUS_VENV}/bin/python")

# C++26 static reflection, by feature test: GCC 16 defines __cpp_impl_reflection with
# -freflection. The flags are tried as given, so a compiler that rejects them fails the check.
if(BLASIUS_TESTS)
    include(CheckCXXSourceCompiles)
    set(BLASIUS_REFLECTION_FLAGS -std=c++26 -freflection CACHE STRING "Flags that turn on C++26 static reflection")
    set(CMAKE_REQUIRED_FLAGS "${BLASIUS_REFLECTION_FLAGS}")
    string(REPLACE ";" " " CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS}")
    # The check compiles at the project's standard unless told otherwise, and -freflection needs C++26.
    # A CMake that knows no C++26 for this compiler stops with an error when asked for it, so then the
    # check is made at the project's standard, where it fails and libclang does the work.
    set(_blasius_saved_std "${CMAKE_CXX_STANDARD}")
    if("cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
        set(CMAKE_CXX_STANDARD 26)
    endif()
    check_cxx_source_compiles([=[
#include <meta>
#if !defined(__cpp_impl_reflection)
#error "no C++26 reflection"
#endif
enum class probe : int { a };
consteval bool one_enumerator() { return std::meta::enumerators_of(^^probe).size() == 1; }
static_assert(one_enumerator());
int main() { return 0; }
]=] BLASIUS_HAVE_REFLECTION)
    unset(CMAKE_REQUIRED_FLAGS)
    set(CMAKE_CXX_STANDARD "${_blasius_saved_std}")
else()
    set(BLASIUS_HAVE_REFLECTION OFF)
endif()

set(_blasius_regen_args --cxx "${CMAKE_CXX_COMPILER}")
if(BLASIUS_HAVE_REFLECTION)
    add_executable(blasius_gen_c_headers tools/gen_c_headers.cpp)
    target_include_directories(blasius_gen_c_headers PRIVATE ${PROJECT_SOURCE_DIR}/include)
    # The project's C++20 must not override -std=c++26; the generator renders every header
    # at compile time, which takes more constexpr steps than GCC's default limit.
    set_target_properties(blasius_gen_c_headers PROPERTIES CXX_STANDARD 26 CXX_EXTENSIONS OFF)
    target_compile_options(blasius_gen_c_headers PRIVATE ${BLASIUS_REFLECTION_FLAGS} -fconstexpr-ops-limit=2000000000)
    list(APPEND _blasius_regen_args --reflection-bin $<TARGET_FILE:blasius_gen_c_headers>)
    message(STATUS "C header generator: reflection (${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION})")
else()
    message(STATUS "C header generator: libclang")
endif()

add_custom_target(regen_c_headers
    COMMAND "${_blasius_venv_python}" "${PROJECT_SOURCE_DIR}/tools/gen_c_headers.py" ${_blasius_regen_args}
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    COMMENT "Regenerating include/blasius/blasius_*.h from include/blasius/abi/"
    VERBATIM)
if(TARGET blasius_gen_c_headers)
    add_dependencies(regen_c_headers blasius_gen_c_headers)
endif()

if(BLASIUS_HAVE_REFLECTION)
    if(EXISTS "${_blasius_venv_python}")
        add_test(NAME codegen.c_headers_paths_agree
                 COMMAND "${_blasius_venv_python}" "${PROJECT_SOURCE_DIR}/tools/gen_c_headers.py" --check-agree
                         --reflection-bin $<TARGET_FILE:blasius_gen_c_headers> --cxx "${CMAKE_CXX_COMPILER}"
                 WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
        set_tests_properties(codegen.c_headers_paths_agree PROPERTIES LABELS "codegen;header")
    else()
        message(STATUS "codegen.c_headers_paths_agree skipped: no ${_blasius_venv_python} (pass -DBLASIUS_VENV=<path>)")
    endif()
endif()

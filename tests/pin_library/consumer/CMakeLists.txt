# SPDX-License-Identifier: Apache-2.0
#
# Out-of-tree consumer of an installed BLASius, driven by pin_library_check.cmake and
# tests/python (the wheel route). It builds a pin library with blasius_add_adapter_pin_library() and a
# runner that loads or links it. It knows nothing about the BLASius source tree except the fixture
# provider's source.
#
#   PIN_FIXTURE_SRC  the Fortran-style fixture provider (src/mgr/test_fortran_provider.c)
#   PIN_STATIC       ON: a STATIC pin archive linked into the runner (a static libblasius.a);
#                    OFF: a shared pin library the runner names in `adapter_pin_libs`
cmake_minimum_required(VERSION 3.24)
project(pin_consumer LANGUAGES C CXX)

set(PIN_FIXTURE_SRC "" CACHE FILEPATH "the fixture provider source")
option(PIN_STATIC "build the pin library as a STATIC archive and link it" OFF)

find_package(BLASius REQUIRED)

# A provider with Fortran-style LAPACK only, so that LAPACKE_dgesv is served through the Adapter.
add_library(pin_fixture MODULE ${PIN_FIXTURE_SRC})
target_compile_definitions(pin_fixture PRIVATE FX_TAG=1 FX_MANGLING=1)

if(PIN_STATIC)
    blasius_add_adapter_pin_library(pins STATIC)
else()
    blasius_add_adapter_pin_library(pins)
endif()

add_executable(pin_runner runner.c)
target_link_libraries(pin_runner PRIVATE BLASius::blasius ${CMAKE_DL_LIBS})
if(NOT APPLE)
    # Every dlopen of the process goes through __wrap_dlopen (runner.c), which records the path.
    target_link_options(pin_runner PRIVATE LINKER:--wrap=dlopen)
endif()
# A static libblasius is C++ code: link the runner as C++ so that the standard library comes with it.
set_target_properties(pin_runner PROPERTIES LINKER_LANGUAGE CXX)
if(PIN_STATIC)
    # Linking the target links the archive whole, so its descriptor reaches the program.
    target_link_libraries(pin_runner PRIVATE pins)
endif()

# SPDX-License-Identifier: Apache-2.0
#
# Provider isolation: ELF targeted rebinding, and the OpenMP runtimes of the
# process on ELF and Mach-O (ADR 0001). Compiled into
# libblasius (the provider load pipeline, src/mgr/provider_isolation.cpp, runs
# it at Swap prepare) and, as a static library, into its own tests.
project(blasius_isolation LANGUAGES C CXX)

add_library(blasius_isolation STATIC elf_rebind.cpp macho_images.cpp macho_runtime.cpp)
set_target_properties(blasius_isolation PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(blasius_isolation PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../utils>
)
target_link_libraries(blasius_isolation PRIVATE ${CMAKE_DL_LIBS})

target_sources(blasius_objects PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/elf_rebind.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/macho_images.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/macho_runtime.cpp)
target_include_directories(blasius_objects PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>)

if(BLASIUS_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_subdirectory(tests)
endif()

# SPDX-License-Identifier: Apache-2.0
# A target in a subdirectory of the project that found the package: the
# automatic check reaches it too.
if(SUB_BARE)
    add_library(lib_sub_bare SHARED ${NAMES_SRC}/stock_lib.c)
    target_include_directories(lib_sub_bare PRIVATE ${REF_HEADERS})
    target_link_libraries(lib_sub_bare PRIVATE BLASius::blasius)
    target_link_options(lib_sub_bare PRIVATE ${_undefined_ok})
endif()

# Not in ALL, and its check must not put it there: it would fail the build.
add_library(lib_sub_excluded SHARED EXCLUDE_FROM_ALL ${NAMES_SRC}/stock_lib.c)
target_include_directories(lib_sub_excluded PRIVATE ${REF_HEADERS})
target_link_libraries(lib_sub_excluded PRIVATE BLASius::blasius)
target_link_options(lib_sub_excluded PRIVATE ${_undefined_ok})

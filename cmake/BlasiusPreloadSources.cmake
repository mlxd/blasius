# SPDX-License-Identifier: Apache-2.0
#
# BLASIUS_PRELOAD_SOURCES: the `preload` provider sources libblasius compiles in
# (ADR 0002). A list of `named` and `global`; empty compiles
# neither in.
#
#   named   the objects in LD_PRELOAD (DYLD_INSERT_LIBRARIES on macOS), by handle
#   global  dlsym(RTLD_DEFAULT), skipping BLASius's own objects
#
# Default: `named;global` on Linux (and other ELF Unix), `named` on Apple, empty
# on Windows, which has no preload. `global` is refused on Apple at configure
# time: Accelerate's legacy CBLAS is already in RTLD_DEFAULT there.
#
# At run time the `preload` field picks among the sources compiled in; asking for
# one that is not compiled in Warns and names this option. The list reaches the
# code as constants in build_config.hpp (src/config/CMakeLists.txt).

# The platform's default list, in `out`.
function(blasius_preload_sources_default out)
    if(APPLE)
        set(${out} "named" PARENT_SCOPE)
    elseif(WIN32)
        set(${out} "" PARENT_SCOPE)
    else()
        set(${out} "named;global" PARENT_SCOPE)
    endif()
endfunction()

# Stops the configure when `sources` lists something this platform does not offer.
function(blasius_check_preload_sources sources)
    foreach(s IN LISTS sources)
        if(NOT s MATCHES "^(named|global)$")
            message(FATAL_ERROR "BLASIUS_PRELOAD_SOURCES: '${s}' is not a preload source; list `named` and/or `global`")
        endif()
    endforeach()
    if(APPLE AND "global" IN_LIST sources)
        message(FATAL_ERROR "BLASIUS_PRELOAD_SOURCES: `global` is not offered on Apple platforms, where Accelerate's "
                            "legacy CBLAS is already in RTLD_DEFAULT; use `named` (DYLD_INSERT_LIBRARIES)")
    endif()
endfunction()

# Declares the cache option (the platform default when unset) and checks it.
macro(blasius_preload_sources_option)
    blasius_preload_sources_default(_blasius_preload_default)
    set(BLASIUS_PRELOAD_SOURCES "${_blasius_preload_default}" CACHE STRING
        "preload provider sources compiled in: a list of `named` and `global` (empty: none); `global` is refused on Apple")
    blasius_check_preload_sources("${BLASIUS_PRELOAD_SOURCES}")
endmacro()

# SPDX-License-Identifier: Apache-2.0
#
# Reference-LAPACK's C interfaces for the Fortran Adapters: the LAPACKE sources
# the LAPACKE Adapter compiles, and CBLAS, whose testing/ drivers run against
# the CBLAS Adapter. The Adapters' generated code and the blasius_lp64 and
# blasius_ilp64 Fortran modules are read out of it too. Included with
# BLASIUS_FORTRAN_ADAPTERS=ON, or when BLASIUS_LAPACK_SRC names a copy, so an
# OFF build downloads nothing. The Fortran entry points don't need it: their
# signatures are made from ext/ref-lapack.arguments.
#
# The release is pinned by URL and SHA-256 in ext/ref-lapack.pin;
# BLASIUS_LAPACK_SRC gives a local copy instead (docs/BUILDING.md, "Building
# offline"). There is no version option: another release needs the committed
# Fortran name table regenerated (docs/DEVELOPMENT.md, "Fortran Adapters").
#
# Sets blasius_ref_lapack_SOURCE_DIR (as FetchContent names it), the source
# tree's root. Tests hand it to scripts as --ref-lapack and to nested BLASius
# builds as BLASIUS_LAPACK_SRC, so a test run downloads nothing.
include(${CMAKE_CURRENT_LIST_DIR}/BlasiusSourceOption.cmake)

set(_pin_file ${PROJECT_SOURCE_DIR}/ext/ref-lapack.pin)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_pin_file})
blasius_source_option(BLASIUS_LAPACK_SRC LABEL Reference-LAPACK DEP blasius_ref_lapack
    PIN ${_pin_file}
    CONTAINS LAPACKE CBLAS)

file(STRINGS ${_pin_file} _pin REGEX "^[a-z0-9]+=")
foreach(_line IN LISTS _pin)
    string(REGEX MATCH "^([a-z0-9]+)=(.*)$" _ "${_line}")
    set(_ref_lapack_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
endforeach()
FetchContent_Declare(blasius_ref_lapack
    URL "${_ref_lapack_url}"
    URL_HASH SHA256=${_ref_lapack_sha256}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    # Populate only: Reference-LAPACK is never added as a project.
    SOURCE_SUBDIR _blasius_populate_only)
FetchContent_MakeAvailable(blasius_ref_lapack)

# BLASIUS_LAPACK_SRC is checked already; this catches CMake's own override.
foreach(_dir IN ITEMS LAPACKE CBLAS)
    if(NOT IS_DIRECTORY "${blasius_ref_lapack_SOURCE_DIR}/${_dir}")
        message(FATAL_ERROR "There is no ${_dir}/ in the Reference-LAPACK source tree\n"
                "  ${blasius_ref_lapack_SOURCE_DIR}\n"
                "FETCHCONTENT_SOURCE_DIR_BLASIUS_REF_LAPACK names it. Use "
                "-DBLASIUS_LAPACK_SRC=<folder or .tar.gz> instead, with the archive from\n  ${_ref_lapack_url}")
    endif()
endforeach()

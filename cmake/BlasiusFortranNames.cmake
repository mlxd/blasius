# SPDX-License-Identifier: Apache-2.0
#
# BLASIUS_HAVE_FORTRAN_NAMES: whether libblasius has the Fortran entry points
# (blasius_dgemm_, blasius_dgemm_64_), and with them the plain-name archives and
# the drop-in libraries (src/compat). They are C++ functions, so every Linux and
# macOS target has them. Windows has none yet.
#
# Internal, not an option: the tests turn it off to build what Windows would get.
# An empty value counts as unset. An older BLASius left one in the cache of a
# build folder on a processor that had no names then.
if("${BLASIUS_HAVE_FORTRAN_NAMES}" STREQUAL "")
    set(BLASIUS_HAVE_FORTRAN_NAMES ${UNIX})
endif()

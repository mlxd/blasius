# SPDX-License-Identifier: Apache-2.0
#
# Licensing: install the licence files and register the licensing checks.
#
# Installed under <datarootdir>/licenses/blasius/ (share/licenses/blasius/),
# install component BLASius_Runtime (none with BLASIUS_INSTALL=OFF):
#   LICENSE      BLASius's own licence (Apache-2.0)
#   NOTICE       third-party notices: OpenBLAS, LAPACK, LAPACKE and GotoBLAS
#   LICENSES/    one full text per licence used in the tree (REUSE layout)
#
# The CTest tests (label `licensing`, in the default test presets) stand in for
# a CI job, which this project doesn't have:
#   licensing.reuse     `reuse lint` passes on the whole tree
#   licensing.untagged  `reuse lint` rejects an untagged file
#   licensing.install   the files above install where they should
#   licensing.notice    NOTICE keeps up with the OpenBLAS pin and reproduces
#                       Reference-LAPACK's licences (registered with
#                       BLASIUS_FORTRAN_ADAPTERS=ON, whose sources hold them)
#   licensing.closure   the built Shipped baseline's dependency closure holds no
#                       LGPL library without a runtime exception, or BLASIUS_LGPL_DEPS
#                       allows it (cmake/LicensingClosure.cmake)
# reuse comes from the tooling venv (<source>/.venv or BLASIUS_VENV, as for the
# lint harness). Without it the two reuse tests report Skipped, not Passed.

set(BLASIUS_LICENSE_INSTALL_DIR ${CMAKE_INSTALL_DATAROOTDIR}/licenses/blasius)
if(BLASIUS_INSTALL)
    install(FILES LICENSE NOTICE
            DESTINATION ${BLASIUS_LICENSE_INSTALL_DIR}
            COMPONENT BLASius_Runtime)
    install(DIRECTORY LICENSES
            DESTINATION ${BLASIUS_LICENSE_INSTALL_DIR}
            COMPONENT BLASius_Runtime
            FILES_MATCHING PATTERN "*.txt")
endif()

if(NOT BLASIUS_TESTS)
    return()
endif()

set(BLASIUS_VENV "$ENV{BLASIUS_VENV}" CACHE PATH
    "Tooling venv holding clang-tidy and reuse (default: <source>/.venv)")
if(NOT BLASIUS_VENV)
    set(BLASIUS_VENV "${PROJECT_SOURCE_DIR}/.venv" CACHE PATH "" FORCE)
endif()

set(_lic_script ${PROJECT_SOURCE_DIR}/tests/licensing_check.cmake)
set(_lic_common -DSRC_DIR=${PROJECT_SOURCE_DIR} -DBUILD_DIR=${PROJECT_BINARY_DIR}
                -DWORK_DIR=${PROJECT_BINARY_DIR}/licensing
                -DREUSE=${BLASIUS_VENV}/bin/reuse)
set(_lic_modes reuse untagged install)
if(BLASIUS_FORTRAN_ADAPTERS)
    list(APPEND _lic_modes notice)
    list(APPEND _lic_common -DLAPACK_SRC=${blasius_ref_lapack_SOURCE_DIR})
endif()
foreach(_mode IN LISTS _lic_modes)
    add_test(NAME licensing.${_mode}
             COMMAND ${CMAKE_COMMAND} ${_lic_common} -DMODE=${_mode} -P ${_lic_script})
    set_tests_properties(licensing.${_mode} PROPERTIES
                         LABELS licensing SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
endforeach()

include(${CMAKE_CURRENT_LIST_DIR}/LicensingClosure.cmake)

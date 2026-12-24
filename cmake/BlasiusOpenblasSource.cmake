# SPDX-License-Identifier: Apache-2.0
#
# BLASIUS_OPENBLAS_SRC: the OpenBLAS source for the Shipped baseline, for a build
# that must not download it. Included just before ext/baseline is added, and only
# when that will fetch the pinned OpenBLAS.
include(${CMAKE_CURRENT_LIST_DIR}/BlasiusSourceOption.cmake)
blasius_source_option(BLASIUS_OPENBLAS_SRC LABEL OpenBLAS DEP blasius_openblas
    PIN ${PROJECT_SOURCE_DIR}/ext/baseline/openblas.pin
    CONTAINS interface lapack-netlib)

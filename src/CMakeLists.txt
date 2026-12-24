# SPDX-License-Identifier: Apache-2.0
# Every subdirectory contributes sources and include directories to the
# internal blasius_objects library (declared in the top-level CMakeLists.txt);
# the exported libblasius is assembled from it.
add_subdirectory(capi)
add_subdirectory(config)
add_subdirectory(isolation)
add_subdirectory(mgr)
add_subdirectory(providers)
add_subdirectory(sparse)
add_subdirectory(utils)

if(BLASIUS_FORTRAN_ADAPTERS)
    add_subdirectory(lapacke_adapter)
    add_subdirectory(cblas_adapter)
endif()

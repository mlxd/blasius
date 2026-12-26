# SPDX-License-Identifier: Apache-2.0
#
# libblasius_gpu from outside (`ctest -L gpu`): what it exports and needs, and its description of
# cuBLAS against the vendor's header. The tests of its behaviour are in src/gpu.

set(BLASIUS_TEST_CUDA_INCLUDE "/opt/cuda/include" CACHE PATH "A CUDA toolkit's headers, for the check of cuBLAS's signatures (gpu.vendor_abi)")

blasius_add_pytest(gpu.library ${CMAKE_CURRENT_SOURCE_DIR}/check_library.py
    --library $<TARGET_FILE:blasius_gpu> --nm ${CMAKE_NM} --readelf ${CMAKE_READELF})
blasius_add_pytest(gpu.vendor_abi ${CMAKE_CURRENT_SOURCE_DIR}/check_vendor_abi.py
    --cxx ${CMAKE_CXX_COMPILER} --cuda-include ${BLASIUS_TEST_CUDA_INCLUDE})
set_tests_properties(gpu.library gpu.vendor_abi PROPERTIES LABELS gpu SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")

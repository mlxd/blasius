# SPDX-License-Identifier: Apache-2.0
#
# cmake -DLIB=<libblasius.so> -DFORTRAN_TABLE=<fortran_functions.inc>
#       -DFORTRAN_NAMES=<ON|OFF> -P check_exports.cmake
#
# libblasius exports only blasius_-prefixed names
# (ADR 0002, ADR 0005), and the configuration and run-time C ABI are among
# them. Of names that end in an underscore, the Fortran entry points (ADR 0014),
# it lists exactly the table's: 155 BLAS and 1934 LAPACK routines, each in both
# widths (blasius_dgemm_, blasius_dgemm_64_), 4178 in all, or none where the
# target has no Fortran names.
cmake_minimum_required(VERSION 3.24)

include(${CMAKE_CURRENT_LIST_DIR}/../shared_object.cmake)
so_exports(${LIB} names)
set(bad ${names})
list(FILTER bad EXCLUDE REGEX "^blasius_")
if(bad)
    list(JOIN bad "\n  " bad_text)
    message(FATAL_ERROR "libblasius exports names without the blasius_ prefix:\n  ${bad_text}")
endif()
foreach(sym IN ITEMS blasius_status_string blasius_provider_spec_parse blasius_provider_spec_format
                     blasius_set_provider blasius_default_provider blasius_set_baseline blasius_default_baseline
                     blasius_set_auto_order blasius_default_auto_order blasius_set_threads blasius_default_threads
                     blasius_set_on_missing blasius_default_on_missing
                     blasius_set_sparse_on_missing blasius_default_sparse_on_missing
                     blasius_set_fortran_unserved blasius_default_fortran_unserved blasius_set_nancheck blasius_default_nancheck
                     blasius_set_row_major blasius_default_row_major blasius_set_load blasius_default_load
                     blasius_set_log blasius_default_log blasius_set_preload blasius_default_preload
                     blasius_set_adapter_pin_libs blasius_default_adapter_pin_libs
                     blasius_set_config_file blasius_set_config_text blasius_explain
                     blasius_private_attribute_next blasius_private_set_discovery_dir
                     blasius_get_slot_info blasius_lookup blasius_lookup_raw blasius_lookup_named
                     blasius_get_coverage blasius_get_route blasius_get_bypasses blasius_scan_bypasses blasius_load_all blasius_register_provider
                     blasius_get_build_info
                     blasius_set_num_threads blasius_get_num_threads blasius_get_effective_num_threads blasius_version)
    if(NOT sym IN_LIST names)
        message(FATAL_ERROR "libblasius does not export ${sym}")
    endif()
endforeach()

set(expected "")
if(FORTRAN_NAMES)
    file(STRINGS ${FORTRAN_TABLE} rows REGEX "^BL_FORTRAN\\(")
    foreach(row IN LISTS rows)
        string(REGEX REPLACE "^BL_FORTRAN\\([A-Z_]+, *([a-z0-9_]+)\\)$" "blasius_\\1_" name "${row}")
        list(APPEND expected ${name} ${name}64_)
    endforeach()
    list(LENGTH expected n)
    if(NOT n EQUAL 4178)
        message(FATAL_ERROR "${FORTRAN_TABLE} gives ${n} Fortran names, not 4178")
    endif()
endif()
set(fortran ${names})
list(FILTER fortran INCLUDE REGEX "_$")
set(missing ${expected})
list(REMOVE_ITEM missing "" ${fortran})
set(extra ${fortran})
list(REMOVE_ITEM extra "" ${expected})
if(missing OR extra)
    message(FATAL_ERROR "the Fortran entry points differ from ${FORTRAN_TABLE}\n  missing: ${missing}\n  extra: ${extra}")
endif()

list(LENGTH names n)
list(LENGTH fortran n_fortran)
message(STATUS "${n} exports, all blasius_-prefixed, ${n_fortran} of them Fortran entry points")

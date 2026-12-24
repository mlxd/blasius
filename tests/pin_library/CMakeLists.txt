# SPDX-License-Identifier: Apache-2.0
#
# blasius_add_adapter_pin_library() and static pin archives, from an installed BLASius
# (ADR 0003 and 0005). Label `pin_library`; the wheel route is python.pin_library
# (tests/python). The in-tree unit tests of the section walk are pin_static.* (src/mgr).
#
#   pin_library.shared  the main build installed; the installed files hash to the main build's
#                       pin-table hash; a shared pin library built from the installed sources and
#                       loaded through adapter_pin_libs
#   pin_library.static  a nested static libblasius.a with the Adapter (it builds netlib LAPACKE, so
#                       it carries the `slow` label: `ctest -L pin_library`); a STATIC pin archive
#                       linked into a program adds a slot with no dlopen
if(NOT BLASIUS_FORTRAN_ADAPTERS OR CMAKE_CROSSCOMPILING)
    return()
endif()

set(_pin_common -DSRC_DIR=${PROJECT_SOURCE_DIR}
                -DBUILD_DIR=${PROJECT_BINARY_DIR}
                -DCC=${CMAKE_C_COMPILER} -DCXX=${CMAKE_CXX_COMPILER}
                -DREADELF=${CMAKE_READELF} -DLAPACK_SRC=${blasius_ref_lapack_SOURCE_DIR}
                -DPIN_TABLE_HASH=${BLASIUS_PIN_TABLE_HASH}
                "-DCONSUMER_C_FLAGS=${CMAKE_C_FLAGS}" "-DCONSUMER_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
                "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}")
set(_pin_script ${CMAKE_CURRENT_SOURCE_DIR}/pin_library_check.cmake)

if(BLASIUS_SHARED AND NOT BLASIUS_WHEEL_LAYOUT)
    add_test(NAME pin_library.shared
             COMMAND ${CMAKE_COMMAND} ${_pin_common} -DMODE=shared -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/shared
                     -P ${_pin_script})
    set_tests_properties(pin_library.shared PROPERTIES LABELS "package;pin_library" RUN_SERIAL TRUE)
endif()
if(APPLE)
    return() # the section walk of a static pin archive is ELF only
endif()
add_test(NAME pin_library.static
         COMMAND ${CMAKE_COMMAND} ${_pin_common} -DMODE=static -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/static
                 -P ${_pin_script})
set_tests_properties(pin_library.static PROPERTIES LABELS "slow;package;pin_library" RUN_SERIAL TRUE TIMEOUT 3600)

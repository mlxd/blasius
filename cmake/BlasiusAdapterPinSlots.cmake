# SPDX-License-Identifier: Apache-2.0
#
# BLASIUS_ADAPTER_PIN_SLOTS: the compiled-in pinned Adapter entries per index
# width (ADR 0005). A spec or named lookup of a LAPACKE
# routine served through the LAPACKE Adapter returns a pinned entry, one per
# (slot, routine, width). Compiled in is the default form in every build:
# default 2 slots, each about 1.3 MB of code across both widths, and each
# compiled as a translation unit of its own (src/mgr/CMakeLists.txt). 0 builds
# none, and such lookups return BLASIUS_STATUS_UNSUPPORTED.
#
# The slot table has room for 64 slots per width whatever this is; the
# compiled-in slots take 0...K-1. Pin libraries take the slots after them:
# runtime pin libraries (the `adapter_pin_libs` field) and static pin archives
# that register themselves at link time, both built with
# blasius_add_adapter_pin_library(<target> [STATIC]) and accepted only from the
# exact same build (BlasiusPinTableHash.cmake). blasius_get_build_info reports
# the value.
#
# blasius_check_adapter_pin_slots(<value>) is a hard configure error unless
# <value> is a non-negative integer no larger than 64. In script mode
# (`cmake -DVALUE=<v> -P BlasiusAdapterPinSlots.cmake`) it checks VALUE, so the
# test suite exercises the same check the configure runs.

set(BLASIUS_ADAPTER_PIN_SLOTS_MAX 64)

function(blasius_check_adapter_pin_slots value)
    if(NOT "${value}" MATCHES "^(0|[1-9][0-9]*)$" OR "${value}" GREATER ${BLASIUS_ADAPTER_PIN_SLOTS_MAX})
        message(FATAL_ERROR "BLASIUS_ADAPTER_PIN_SLOTS must be a non-negative integer (no leading zeros) no larger than "
                "${BLASIUS_ADAPTER_PIN_SLOTS_MAX} (got '${value}')")
    endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    blasius_check_adapter_pin_slots("${VALUE}")
    message(STATUS "BLASIUS_ADAPTER_PIN_SLOTS='${VALUE}' accepted")
endif()

# SPDX-License-Identifier: Apache-2.0
#
# ctest script: run one netlib CBLAS test driver and judge its report.
#   cmake -DDRIVER=<exe> [-DINPUT=<input file>] -DOUTPUT=<report> -P run_driver.cmake
#
# The drivers exit 0 whatever happens; the report says how it went. Any
# failure banner fails the test; a report with no PASS line does too. A
# driver whose Fortran BLAS won't load prints "netlib CBLAS suite skipped",
# which the test's SKIP_REGULAR_EXPRESSION turns into a skip.

set(args OUTPUT_FILE "${OUTPUT}" ERROR_FILE "${OUTPUT}.err")
if(DEFINED INPUT)
    list(APPEND args INPUT_FILE "${INPUT}")
endif()
execute_process(COMMAND "${DRIVER}" ${args} RESULT_VARIABLE rc)
file(READ "${OUTPUT}" report)
file(READ "${OUTPUT}.err" errors)
message("${report}")
if(errors)
    message("stderr:\n${errors}")
endif()
if(report MATCHES "netlib CBLAS suite skipped")
    return()
endif()
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "${DRIVER} exited with ${rc}")
endif()
# Failure banners of the level 1 (FAIL), 2 and 3 drivers (FAILED, *****,
# SUSPECT, TESTS ABANDONED, ILLEGAL VALUE ... NOT DETECTED).
foreach(bad "FAIL" "\\*\\*\\*\\*\\*" "SUSPECT" "ABANDONED")
    if(report MATCHES "${bad}")
        message(FATAL_ERROR "${DRIVER}: the report shows a failure (${bad})")
    endif()
endforeach()
if(NOT report MATCHES "PASS")
    message(FATAL_ERROR "${DRIVER}: no PASS in the report")
endif()

# SPDX-License-Identifier: Apache-2.0
#
# With no provider to find, both Errors name the settings that serve the width
# of the call. BLASIUS_DENSE_PROVIDER sets one width only (LP64 by default), so
# an ILP64 message that suggested it would not help.
#
# A copy of libblasius in an empty directory has no Shipped baseline beside it.
#
#   cmake -DEXE=... -DLIB=... -DSONAME=... -DWIDTH=lp64|ilp64 -DWORK_DIR=... -P no_provider_check.cmake

include(${CMAKE_CURRENT_LIST_DIR}/../shared_object.cmake)
file(REMOVE_RECURSE ${WORK_DIR})
file(MAKE_DIRECTORY ${WORK_DIR})
file(COPY_FILE ${LIB} ${WORK_DIR}/${SONAME})

set(clean --unset=BLASIUS_CONFIG --unset=BLASIUS_LOG --unset=BLASIUS_DEFAULT_WIDTH)
foreach(name IN ITEMS DENSE DENSE_LP64 DENSE_ILP64 DENSE_ALL)
    list(APPEND clean --unset=BLASIUS_${name}_PROVIDER --unset=BLASIUS_${name}_BASELINE)
endforeach()
execute_process(COMMAND ${CMAKE_COMMAND} -E env ${clean} ${SO_PATH_VARIABLE}=${WORK_DIR} ${EXE} ${WIDTH}
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0 OR out MATCHES "served")
    message(FATAL_ERROR "the call was served; the test needs a libblasius with no provider:\n${out}${err}")
endif()

string(TOUPPER ${WIDTH} upper)
foreach(which IN ITEMS "no ${upper} provider (is configured|could be loaded)" "cannot dispatch 'cblas_ddot'")
    string(REGEX MATCH "[^\n]*${which}[^\n]*" line "${err}")
    if(NOT line)
        message(FATAL_ERROR "no Error matches \"${which}\":\n${err}")
    endif()
    foreach(setting IN ITEMS "BLASIUS_DENSE_${upper}_PROVIDER" "dense.${WIDTH}.provider")
        string(FIND "${line}" "${setting}" at)
        if(at EQUAL -1)
            message(FATAL_ERROR "the Error does not name ${setting}:\n${line}")
        endif()
    endforeach()
endforeach()

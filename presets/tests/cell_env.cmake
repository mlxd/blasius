# SPDX-License-Identifier: Apache-2.0
#
# The command blasius_register_cell_tests runs for the helper's own smoke tests:
# checks that the cell's axes arrive in the environment and agree with its id.

foreach(var ID PLATFORM PROVIDER WIDTH KIND MODE)
  if(NOT DEFINED ENV{BLASIUS_CELL_${var}} OR "$ENV{BLASIUS_CELL_${var}}" STREQUAL "")
    message(FATAL_ERROR "BLASIUS_CELL_${var} is not set")
  endif()
endforeach()
set(spelled "$ENV{BLASIUS_CELL_PLATFORM}/$ENV{BLASIUS_CELL_PROVIDER}/$ENV{BLASIUS_CELL_WIDTH}/$ENV{BLASIUS_CELL_KIND}/$ENV{BLASIUS_CELL_MODE}")
if(NOT spelled STREQUAL "$ENV{BLASIUS_CELL_ID}")
  message(FATAL_ERROR "axes '${spelled}' do not match id '$ENV{BLASIUS_CELL_ID}'")
endif()

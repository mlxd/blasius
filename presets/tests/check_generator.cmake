# SPDX-License-Identifier: Apache-2.0
#
# Exercises the generator on fixture facts files:
#   fixture_exclusion.toml           a hand-written cell exclusion reaches cells.json
#   fixture_pending.toml             support = pending keeps the cell and carries its
#                                    support_reason into cells.json
#   fixture_bad_discovery.toml       a loader location before another location is refused
#   fixture_bad_floor_noreason.toml  a floor with an empty reason is refused
# and on variants of them written into WORK, so no fixture file holds a retired key:
#   an exclusion or a floor carrying the retired `ticket` is refused
#   a location carrying the retired `ref`, or no `source`, is refused
#   a pending provider carrying the retired `support_ticket`, or no
#   `support_reason`, is refused
#
#   cmake -DPYTHON=<py> -DGEN=<gen_presets.py> -DFIXTURES=<dir> -DHELPER=<BlasiusCells.cmake>
#         -DWORK=<scratch dir> -P check_generator.cmake

include("${HELPER}")
file(REMOVE_RECURSE "${WORK}")

# Runs the generator on <facts> and expects it to refuse them with a message that
# matches <pattern>; <what> describes the bad input in the error.
function(expect_refusal facts out pattern what)
  execute_process(
    COMMAND "${PYTHON}" -I "${GEN}" --facts "${facts}" --output-dir "${WORK}/${out}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE log ERROR_VARIABLE log)
  if(rc EQUAL 0)
    message(SEND_ERROR "the generator accepted ${what}")
  elseif(NOT log MATCHES "${pattern}")
    message(SEND_ERROR "the refusal of ${what} does not match '${pattern}':\n${log}")
  endif()
endfunction()

# Writes WORK/<name>.toml: fixture <src> with <old> replaced by <new>, failing if
# <old> is not in it (so a fixture edit cannot silently turn the case into a no-op).
function(derive_fixture name src old new)
  file(READ "${FIXTURES}/${src}" text)
  string(FIND "${text}" "${old}" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "${src} has no '${old}' to derive ${name}.toml from")
  endif()
  string(REPLACE "${old}" "${new}" text "${text}")
  file(WRITE "${WORK}/${name}.toml" "${text}")
endfunction()

execute_process(
  COMMAND "${PYTHON}" -I "${GEN}" --facts "${FIXTURES}/fixture_exclusion.toml" --output-dir "${WORK}/good"
  RESULT_VARIABLE rc OUTPUT_VARIABLE log ERROR_VARIABLE log)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "generator rejected fixture_exclusion.toml:\n${log}")
endif()

set(cells "${WORK}/good/cells.json")
foreach(mode preload-named preload-global)
  set(id "linux-x86_64/toy/lp64/prefixed/${mode}")
  blasius_cell_field("${cells}" "${id}" status status)
  blasius_cell_field("${cells}" "${id}" exclusion excl)
  if(NOT status STREQUAL "excluded" OR NOT excl STREQUAL "toy-no-prefixed-preload")
    message(SEND_ERROR "${id}: status '${status}', exclusion '${excl}'")
  endif()
endforeach()
blasius_cell_field("${cells}" "linux-x86_64/toy/lp64/prefixed/runtime-load" status status)
if(NOT status STREQUAL "supported")
  message(SEND_ERROR "runtime-load should stay supported, got '${status}'")
endif()
blasius_cells_select(sup FILE "${cells}" STATUS supported PLATFORM linux-x86_64 PROVIDER toy KIND prefixed MODE preload-named)
if(NOT "${sup}" STREQUAL "")
  message(SEND_ERROR "an excluded cell is listed as supported: ${sup}")
endif()

# support = pending keeps the cell and carries its reason.
execute_process(
  COMMAND "${PYTHON}" -I "${GEN}" --facts "${FIXTURES}/fixture_pending.toml" --output-dir "${WORK}/pending"
  RESULT_VARIABLE rc OUTPUT_VARIABLE log ERROR_VARIABLE log)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "generator rejected fixture_pending.toml:\n${log}")
endif()
set(id "linux-x86_64/toy/lp64/prefixed/runtime-load")
blasius_cell_field("${WORK}/pending/cells.json" "${id}" status status)
blasius_cell_field("${WORK}/pending/cells.json" "${id}" support_reason why)
if(NOT status STREQUAL "pending" OR NOT why STREQUAL "A fixture: waits on a licence measurement")
  message(SEND_ERROR "${id}: status '${status}', support_reason '${why}'")
endif()

expect_refusal("${FIXTURES}/fixture_bad_discovery.toml" bad_discovery
  "loader location comes last" "a loader location before an install directory")

expect_refusal("${FIXTURES}/fixture_bad_floor_noreason.toml" bad_floor_noreason
  "floors\\[0\\]: empty reason" "a floor with no reason")

# The retired keys are refused with a message that names what replaced them.
derive_fixture(bad_exclusion_ticket fixture_exclusion.toml "reason = \"A fixture exclusion\"\n"
  "reason = \"A fixture exclusion\"\nticket = \"an issue link\"\n")
expect_refusal("${WORK}/bad_exclusion_ticket.toml" bad_exclusion_ticket
  "exclusions\\[0\\]: 'ticket' was dropped: 'reason' states the fact" "an exclusion with a ticket")
derive_fixture(bad_floor_ticket fixture_bad_floor_noreason.toml "reason = \"\"\n"
  "reason = \"A fixture floor\"\nticket = \"an issue link\"\n")
expect_refusal("${WORK}/bad_floor_ticket.toml" bad_floor_ticket
  "floors\\[0\\]: 'ticket' was dropped: 'reason' states the fact" "a floor with a ticket")

set(platform_table "[providers.toy.platforms.linux-x86_64]\n")
derive_fixture(bad_location_ref fixture_exclusion.toml "${platform_table}"
  "${platform_table}discovery = [{ kind = \"loader\", ref = \"an issue link\" }]\n")
expect_refusal("${WORK}/bad_location_ref.toml" bad_location_ref
  "discovery\\[0\\]: a location's 'ref' is now 'source'" "a location with a ref")
derive_fixture(bad_location_nosource fixture_exclusion.toml "${platform_table}"
  "${platform_table}discovery = [{ kind = \"loader\" }]\n")
expect_refusal("${WORK}/bad_location_nosource.toml" bad_location_nosource
  "discovery\\[0\\]: every location needs a 'source'" "a location with no source")

derive_fixture(bad_support_ticket fixture_pending.toml "support_reason =" "support_ticket =")
expect_refusal("${WORK}/bad_support_ticket.toml" bad_support_ticket
  "providers\\.toy: 'support_ticket' is now 'support_reason'" "a provider with a support_ticket")
derive_fixture(bad_pending_noreason fixture_pending.toml
  "support_reason = \"A fixture: waits on a licence measurement\"\n" "")
expect_refusal("${WORK}/bad_pending_noreason.toml" bad_pending_noreason
  "support = pending needs a support_reason" "a pending provider with no support_reason")

message(STATUS "generator fixtures behave")

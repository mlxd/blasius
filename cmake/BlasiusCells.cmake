# SPDX-License-Identifier: Apache-2.0
#
# Helpers that read presets/generated/cells.json.
#
# Needs CMake >= 3.19 for string(JSON). Works in script mode (cmake -P) as well as
# in a project, except blasius_register_cell_tests, which calls add_test.
#
# A cell id is "<platform>/<provider>/<width>/<kind>/<mode>", for example
#   linux-x86_64/mkl/ilp64/prefixed/dynamic-link
# cells.json holds the ids per status in the top-level "supported" and "pending"
# arrays, and every cell's details under "cells"."<id>".
#
#   blasius_cells_host_platform(<out>)
#   blasius_cells_select(<out> FILE <cells.json> [STATUS supported|pending]
#                        [PLATFORM ...] [PROVIDER ...] [WIDTH ...] [KIND ...] [MODE ...])
#   blasius_cell_field(<file> <id> <field> <out>)      scalar; empty if absent
#   blasius_cell_list(<file> <id> <field> <out>)       array field as a CMake list
#   blasius_cells_refusal_applies(<file> <refusal-id> <platform> <out>)
#   blasius_register_cell_tests(NAME <prefix> FILE <cells.json> COMMAND <cmd...>
#                               [STATUS ...] [PLATFORM ...] [PROVIDER ...]
#                               [LABELS <label>...] [COUNT_VAR <var>])
#     LABELS takes one argument per label (`LABELS presets cells`): a quoted
#     "presets;cells" stays one label spelled with a `;`.

if(CMAKE_VERSION VERSION_LESS 3.19)
  message(FATAL_ERROR "BlasiusCells.cmake needs CMake >= 3.19 for string(JSON)")
endif()

# Platform id of the machine CMake runs on, using the cells.json spelling.
function(blasius_cells_host_platform out)
  if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    set(os linux)
  elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(os macos)
  else()
    set(os "${CMAKE_HOST_SYSTEM_NAME}")
  endif()
  string(TOLOWER "${CMAKE_HOST_SYSTEM_PROCESSOR}" arch)
  if(arch STREQUAL "amd64")
    set(arch x86_64)
  endif()
  if(arch STREQUAL "aarch64" AND os STREQUAL "macos")
    set(arch arm64)
  endif()
  if(arch STREQUAL "arm64" AND os STREQUAL "linux")
    set(arch aarch64)
  endif()
  set(${out} "${os}-${arch}" PARENT_SCOPE)
endfunction()

# Ids of the cells with the given status that match every filter that is given.
function(blasius_cells_select out)
  cmake_parse_arguments(PARSE_ARGV 1 A "" "FILE;STATUS" "PLATFORM;PROVIDER;WIDTH;KIND;MODE")
  if(NOT A_FILE)
    message(FATAL_ERROR "blasius_cells_select: FILE is required")
  endif()
  if(NOT A_STATUS)
    set(A_STATUS supported)
  endif()
  file(READ "${A_FILE}" doc)
  string(JSON ids GET "${doc}" "${A_STATUS}")
  string(JSON n LENGTH "${ids}")
  set(result "")
  if(n GREATER 0)
    math(EXPR last "${n} - 1")
    foreach(i RANGE ${last})
      string(JSON id GET "${ids}" ${i})
      string(REPLACE "/" ";" parts "${id}")
      list(GET parts 0 platform)
      list(GET parts 1 provider)
      list(GET parts 2 width)
      list(GET parts 3 kind)
      list(GET parts 4 mode)
      set(keep TRUE)
      foreach(axis PLATFORM PROVIDER WIDTH KIND MODE)
        string(TOLOWER "${axis}" lower)
        if(DEFINED A_${axis})
          list(FIND A_${axis} "${${lower}}" at)
          if(at EQUAL -1)
            set(keep FALSE)
          endif()
        endif()
      endforeach()
      if(keep)
        list(APPEND result "${id}")
      endif()
    endforeach()
  endif()
  set(${out} "${result}" PARENT_SCOPE)
endfunction()

# One scalar field of a cell. Booleans come back as ON/OFF. Empty when absent.
function(blasius_cell_field file id field out)
  file(READ "${file}" doc)
  string(JSON value ERROR_VARIABLE err GET "${doc}" cells "${id}" "${field}")
  if(err)
    set(value "")
  endif()
  set(${out} "${value}" PARENT_SCOPE)
endfunction()

# One array-of-strings field of a cell, as a CMake list. Empty when absent.
function(blasius_cell_list file id field out)
  file(READ "${file}" doc)
  string(JSON arr ERROR_VARIABLE err GET "${doc}" cells "${id}" "${field}")
  set(result "")
  if(NOT err)
    string(JSON n LENGTH "${arr}")
    if(n GREATER 0)
      math(EXPR last "${n} - 1")
      foreach(i RANGE ${last})
        string(JSON item GET "${arr}" ${i})
        list(APPEND result "${item}")
      endforeach()
    endif()
  endif()
  set(${out} "${result}" PARENT_SCOPE)
endfunction()

# The providers (or provider pairs, joined with "+") a refusal applies to on a platform.
function(blasius_cells_refusal_applies file refusal_id platform out)
  file(READ "${file}" doc)
  string(JSON n LENGTH "${doc}" refusals)
  set(result "")
  math(EXPR last "${n} - 1")
  foreach(i RANGE ${last})
    string(JSON id GET "${doc}" refusals ${i} id)
    if(id STREQUAL refusal_id)
      string(JSON arr ERROR_VARIABLE err GET "${doc}" refusals ${i} applies "${platform}")
      if(NOT err)
        string(JSON m LENGTH "${arr}")
        math(EXPR mlast "${m} - 1")
        foreach(j RANGE ${mlast})
          string(JSON item GET "${arr}" ${j})
          # A pair is itself an array: ["a","b"].
          string(JSON kind ERROR_VARIABLE kerr TYPE "${arr}" ${j})
          if(kind STREQUAL "ARRAY")
            string(JSON a GET "${arr}" ${j} 0)
            string(JSON b GET "${arr}" ${j} 1)
            list(APPEND result "${a}+${b}")
          else()
            list(APPEND result "${item}")
          endif()
        endforeach()
      endif()
    endif()
  endforeach()
  set(${out} "${result}" PARENT_SCOPE)
endfunction()

# Register one CTest test per selected cell. The command runs with the cell's axes
# in BLASIUS_CELL_ID, _PLATFORM, _PROVIDER, _WIDTH, _KIND and _MODE. Defaults to the
# host platform and to supported cells only, so provider jobs need no list of cells.
function(blasius_register_cell_tests)
  cmake_parse_arguments(PARSE_ARGV 0 A "" "NAME;FILE;COUNT_VAR" "COMMAND;STATUS;PLATFORM;PROVIDER;LABELS")
  if(NOT A_NAME OR NOT A_FILE OR NOT A_COMMAND)
    message(FATAL_ERROR "blasius_register_cell_tests: NAME, FILE and COMMAND are required")
  endif()
  if(NOT A_STATUS)
    set(A_STATUS supported)
  endif()
  if(NOT A_PLATFORM)
    blasius_cells_host_platform(A_PLATFORM)
  endif()
  set(count 0)
  foreach(status IN LISTS A_STATUS)
    set(filters PLATFORM ${A_PLATFORM})
    if(A_PROVIDER)
      list(APPEND filters PROVIDER ${A_PROVIDER})
    endif()
    blasius_cells_select(ids FILE "${A_FILE}" STATUS ${status} ${filters})
    foreach(id IN LISTS ids)
      string(REPLACE "/" ";" parts "${id}")
      list(GET parts 0 platform)
      list(GET parts 1 provider)
      list(GET parts 2 width)
      list(GET parts 3 kind)
      list(GET parts 4 mode)
      add_test(NAME "${A_NAME}/${id}" COMMAND ${A_COMMAND})
      set_tests_properties("${A_NAME}/${id}" PROPERTIES
        LABELS "${A_LABELS}"
        ENVIRONMENT "BLASIUS_CELL_ID=${id};BLASIUS_CELL_PLATFORM=${platform};BLASIUS_CELL_PROVIDER=${provider};BLASIUS_CELL_WIDTH=${width};BLASIUS_CELL_KIND=${kind};BLASIUS_CELL_MODE=${mode}")
      math(EXPR count "${count} + 1")
    endforeach()
  endforeach()
  if(A_COUNT_VAR)
    set(${A_COUNT_VAR} ${count} PARENT_SCOPE)
  endif()
endfunction()

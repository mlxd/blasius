# SPDX-License-Identifier: Apache-2.0
#
# `blasius info` end to end, run with cmake -P:
#
#   -DBLASIUS=<blasius> -DPROBE=<info_probe> -DFAKE=<fake, plain names>
#   -DFAKE64=<fake, plain + _64> -DWORK=<scratch dir> -DMODE=<match|missing|crash|usage>
#
# The fakes stand in for providers as in bench_e2e.cmake, and every run clears
# the BLASIUS_* variables it inherits.
#
#   match    for every Slot, the Active provider, its library, and the
#            provider setting with its origin are what info_probe, a program
#            started from the same environment, gets from blasius_get_slot_info
#            and blasius_explain; available and missing providers are told apart.
#   missing  a configured provider that does not exist: exit status 0, the
#            fallback shown as Active and the reason among the Warnings; the
#            same under on_missing=abort, with sparse.on_missing beside it, and
#            with an unreadable config file.
#   crash    a provider that dies while loading: exit status 0, reported as
#            such, and the other Slots still shown.
#   usage    the command line: --help, --version, no or an unknown command.
#
# macOS has no preset for the words mkl and aocl, and finds openblas in the
# Homebrew keg first, so the runs there use Accelerate, and a fake by its path.
# Linux on aarch64 has neither word: there armpl stands where mkl does.

foreach(_v IN ITEMS BLASIUS PROBE FAKE FAKE64 WORK MODE)
    if(NOT DEFINED ${_v})
        message(FATAL_ERROR "info_e2e.cmake: -D${_v}= is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/mklroot/lib" "${WORK}/aocl" "${WORK}/armpl/lib" "${WORK}/ld")
file(COPY_FILE "${FAKE64}" "${WORK}/mklroot/lib/libmkl_rt.so.3")
file(COPY_FILE "${FAKE}" "${WORK}/armpl/lib/libarmpl_lp64_mp.so")
file(COPY_FILE "${FAKE}" "${WORK}/armpl/lib/libarmpl_ilp64_mp.so") # ArmPL has plain names in both widths
file(COPY_FILE "${FAKE}" "${WORK}/ld/libopenblas.so.0")

# The vendor library of this processor, and its file at LP64.
set(_x86 ON)
set(_vendor mkl)
set(_vendor_file libmkl_rt.so.3)
if(PROCESSOR MATCHES "^(aarch64|arm64)$")
    set(_x86 OFF)
    set(_vendor armpl)
    set(_vendor_file libarmpl_lp64_mp.so)
endif()

# Run a program with `extra_env` (NAME=VALUE items) and no other BLASIUS_*
# variable; sets rc, out (stdout) and err (stderr).
function(run extra_env)
    set(_unset)
    execute_process(COMMAND ${CMAKE_COMMAND} -E environment OUTPUT_VARIABLE _env)
    string(REGEX MATCHALL "(^|\n)BLASIUS_[A-Z0-9_]+=" _names "${_env}")
    foreach(_name IN LISTS _names)
        string(REGEX REPLACE "[\n=]" "" _name "${_name}")
        list(APPEND _unset --unset=${_name})
    endforeach()
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E env ${_unset} --unset=BENCH_FAKE_REPORT --unset=BENCH_FAKE_CRASH --unset=ARMPL_LIBRARIES
                MKLROOT=${WORK}/mklroot AOCL_ROOT=${WORK}/aocl ARMPL_DIR=${WORK}/armpl "LD_LIBRARY_PATH=${WORK}/ld:$ENV{LD_LIBRARY_PATH}"
                ${extra_env} ${ARGN}
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    message(STATUS "${extra_env} ${ARGN} -> ${_rc}\n${_out}${_err}")
    set(rc "${_rc}" PARENT_SCOPE)
    set(out "${_out}" PARENT_SCOPE)
    set(err "${_err}" PARENT_SCOPE)
endfunction()

# Run `blasius info`, which must succeed and keep stderr clean.
function(run_info extra_env)
    run("${extra_env}" ${BLASIUS} info)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "${MODE}: blasius info must exit 0, got '${rc}'")
    endif()
    if(NOT err STREQUAL "")
        message(FATAL_ERROR "${MODE}: blasius info must not write to stderr")
    endif()
    set(out "${out}" PARENT_SCOPE)
endfunction()

# Fail unless `text` contains `needle` (a plain string).
function(expect_has text needle)
    string(FIND "${text}" "${needle}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "${MODE}: expected to find '${needle}' in\n${text}")
    endif()
endfunction()

# Set `section` to the part of `out` about one Slot.
function(section_of key)
    string(FIND "${out}" "\n${key}\n" _from)
    if(_from EQUAL -1)
        message(FATAL_ERROR "${MODE}: no section for ${key}")
    endif()
    math(EXPR _from "${_from} + 1")
    string(SUBSTRING "${out}" ${_from} -1 _rest)
    string(FIND "${_rest}" "\n\n" _to)
    string(SUBSTRING "${_rest}" 0 ${_to} _rest)
    set(section "${_rest}\n" PARENT_SCOPE)
endfunction()

set(_slots dense.lp64 dense.ilp64 sparse.lp64 sparse.ilp64)

# Fail unless every section of `out` agrees with info_probe in the same environment.
function(expect_probe_agrees extra_env)
    set(_info "${out}")
    foreach(_key IN LISTS _slots)
        run("${extra_env}" ${PROBE} ${_key})
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR "${MODE}: info_probe ${_key} failed (${rc})")
        endif()
        if(NOT out MATCHES "^([^\n]*)\n([^\n]*)\n([^\n]*)\n([^\n]*)\n$")
            message(FATAL_ERROR "${MODE}: info_probe ${_key} printed something else")
        endif()
        set(_name "${CMAKE_MATCH_1}")
        set(_path "${CMAKE_MATCH_2}")
        set(_value "${CMAKE_MATCH_3}")
        set(_origin "${CMAKE_MATCH_4}")
        set(out "${_info}")
        section_of(${_key})
        if(_name STREQUAL "")
            expect_has("${section}" "Active provider: none")
        elseif(_path STREQUAL "")
            expect_has("${section}" "Active provider: ${_name}  (built in)\n")
        else()
            expect_has("${section}" "Active provider: ${_name}  ${_path}\n")
        endif()
        if(_origin STREQUAL "")
            expect_has("${section}" "${_key}.provider = ${_value}  [default]\n")
        else()
            expect_has("${section}" "${_key}.provider = ${_value}  [")
            expect_has("${section}" ": ${_origin}]\n")
        endif()
    endforeach()
endfunction()

if(MODE STREQUAL "match")
    # Nothing configured.
    run_info("BLASIUS_CONFIG=")
    expect_has("${out}" "config file: none (BLASIUS_CONFIG is empty)\n")
    expect_probe_agrees("BLASIUS_CONFIG=")
    foreach(_width IN ITEMS lp64 ilp64)
        expect_has("${out}" "    dense.${_width}.baseline = shipped-baseline  [default]\n")
        expect_has("${out}" "    sparse.${_width}.baseline = reference  [default]\n")
    endforeach()

    # A config file, with one of its lines outranked by the environment.
    set(_conf "${WORK}/blasius.toml")
    if(APPLE)
        set(_fake "${WORK}/ld/libopenblas.so.0")
        file(WRITE "${_conf}" "threads = 3\ndense.lp64.provider = \"${_fake}\"\ndense.ilp64.provider = \"${_fake}\"\n")
        set(_env "BLASIUS_CONFIG=${_conf};BLASIUS_DENSE_ILP64_PROVIDER=accelerate")
        run_info("${_env}")
        expect_has("${out}" "config file: ${_conf}  [BLASIUS_CONFIG]\n")
        expect_has("${out}" "threads = 3  [config file: ${_conf}:1]\n")
        expect_probe_agrees("${_env}")
        section_of(dense.lp64)
        expect_has("${section}" "dense.lp64.provider = ${_fake}  [config file: ${_conf}:2]\n")
        if(NOT section MATCHES "\n    accelerate +[^\n]*/Accelerate\n")
            message(FATAL_ERROR "match: Accelerate must be listed as found")
        endif()
        section_of(dense.ilp64)
        expect_has("${section}" "dense.ilp64.provider = accelerate  [environment: BLASIUS_DENSE_ILP64_PROVIDER]\n")
        expect_has("${section}" "not used: ${_fake}  [config file: ${_conf}:3]")
        return()
    endif()
    file(WRITE "${_conf}" "threads = 3\ndense.lp64.provider = \"openblas\"\ndense.ilp64.provider = \"openblas\"\n")
    set(_env "BLASIUS_CONFIG=${_conf};BLASIUS_DENSE_ILP64_PROVIDER=${_vendor}")
    run_info("${_env}")
    expect_has("${out}" "config file: ${_conf}  [BLASIUS_CONFIG]\n")
    expect_has("${out}" "threads = 3  [config file: ${_conf}:1]\n")
    expect_has("${out}" "row_major = exact  [default]\n")
    expect_probe_agrees("${_env}")
    section_of(dense.lp64)
    expect_has("${section}" "dense.lp64.provider = openblas  [config file: ${_conf}:2]\n")
    if(NOT section MATCHES "\n    openblas +[^\n]*libopenblas.so.0\n" OR NOT section MATCHES "\n    ${_vendor} +[^\n]*${_vendor_file}\n")
        message(FATAL_ERROR "match: the fake openblas and ${_vendor} must be listed as found")
    endif()
    if(_x86 AND NOT section MATCHES "\n    aocl +not available")
        message(FATAL_ERROR "match: aocl must be listed as not available")
    endif()
    section_of(dense.ilp64)
    expect_has("${section}" "dense.ilp64.provider = ${_vendor}  [environment: BLASIUS_DENSE_ILP64_PROVIDER]\n")
    expect_has("${section}" "not used: openblas  [config file: ${_conf}:3]")
    section_of(sparse.lp64)
    if(NOT section MATCHES "\n    reference +built in\n" OR (_x86 AND NOT section MATCHES "\n    mkl +not available"))
        message(FATAL_ERROR "match: sparse has its reference provider, and the fake mkl has no sparse entry points")
    endif()

elseif(MODE STREQUAL "missing")
    set(_env "BLASIUS_CONFIG=;BLASIUS_DENSE_LP64_PROVIDER=/nonexistent/libnone.so;BLASIUS_DENSE_ILP64_PROVIDER=aocl;BLASIUS_SPARSE_LP64_PROVIDER=mkl")
    run_info("${_env}")
    expect_probe_agrees("${_env}")
    expect_has("${out}" "\nWarnings\n")
    expect_has("${out}" "  dense.lp64.provider = '/nonexistent/libnone.so'")
    expect_has("${out}" "  dense.ilp64.provider = 'aocl'")
    expect_has("${out}" "  sparse.lp64.provider = 'mkl'")

    # No fallback allowed: no Active provider, and still a report.
    run_info("${_env};BLASIUS_ON_MISSING=abort")
    section_of(dense.lp64)
    expect_has("${section}" "Active provider: none")
    expect_has("${out}" "    on_missing = abort  [environment: BLASIUS_ON_MISSING]\n")
    expect_has("${out}" "    sparse.on_missing = (unset)  [default]\n")
    expect_has("${out}" "    fortran.unserved = info  [default]\n")
    section_of(sparse.lp64)
    expect_has("${section}" "Active provider: none")
    expect_probe_agrees("${_env};BLASIUS_ON_MISSING=abort")

    # Sparse has a choice of its own, here against on_missing in both directions.
    file(WRITE "${WORK}/sparse.toml" "sparse.on_missing = \"baseline\"\n")
    string(REPLACE "BLASIUS_CONFIG=" "BLASIUS_CONFIG=${WORK}/sparse.toml" _env_file "${_env}")
    run_info("${_env_file};BLASIUS_ON_MISSING=abort")
    expect_has("${out}" "    sparse.on_missing = baseline  [config file: ${WORK}/sparse.toml:1]\n")
    section_of(sparse.lp64)
    expect_has("${section}" "Active provider: reference  (built in)\n")
    run_info("${_env_file};BLASIUS_SPARSE_ON_MISSING=status")
    expect_has("${out}" "    sparse.on_missing = status  [environment: BLASIUS_SPARSE_ON_MISSING]\n")
    expect_has("${out}" "not used: baseline  [config file: ${WORK}/sparse.toml:1]")
    section_of(sparse.lp64)
    expect_has("${section}" "Active provider: none")
    if(NOT section MATCHES "\n    reference +built in\n" OR (_x86 AND NOT APPLE AND NOT section MATCHES "\n    mkl +not available"))
        message(FATAL_ERROR "missing: the user's sparse.on_missing must not change which providers are listed")
    endif()
    if(APPLE AND section MATCHES "\n    (mkl|aocl) ")
        message(FATAL_ERROR "missing: macOS offers neither mkl nor aocl for sparse")
    endif()

    file(WRITE "${WORK}/fortran.toml" "fortran.unserved = \"abort\"\n")
    run_info("BLASIUS_CONFIG=${WORK}/fortran.toml")
    expect_has("${out}" "    fortran.unserved = abort  [config file: ${WORK}/fortran.toml:1]\n")
    run_info("BLASIUS_CONFIG=${WORK}/fortran.toml;BLASIUS_FORTRAN_UNSERVED=info")
    expect_has("${out}" "    fortran.unserved = info  [environment: BLASIUS_FORTRAN_UNSERVED]\n")

    # A config file that is not there, and BLASius told to log nothing.
    run_info("BLASIUS_CONFIG=${WORK}/none.toml;BLASIUS_LOG=off")
    expect_has("${out}" "config file: ${WORK}/none.toml  [BLASIUS_CONFIG]  (no such file)\n")
    expect_has("${out}" "cannot read BLASIUS_CONFIG file")

elseif(MODE STREQUAL "crash" AND APPLE)
    run_info("BLASIUS_CONFIG=;BENCH_FAKE_CRASH=openblas;BLASIUS_DENSE_LP64_PROVIDER=${WORK}/ld/libopenblas.so.0")
    section_of(dense.lp64)
    expect_has("${section}" "Active provider: none: worker died (signal ")
    if(NOT section MATCHES "\n    accelerate +[^\n]*/Accelerate\n")
        message(FATAL_ERROR "crash: only the provider that dies is not available")
    endif()
    section_of(sparse.ilp64)
    expect_has("${section}" "Active provider: reference  (built in)\n")

elseif(MODE STREQUAL "crash")
    run_info("BLASIUS_CONFIG=;BENCH_FAKE_CRASH=${_vendor};BLASIUS_DENSE_LP64_PROVIDER=${_vendor}")
    section_of(dense.lp64)
    expect_has("${section}" "Active provider: none: worker died (signal ")
    if(NOT section MATCHES "\n    ${_vendor} +not available: worker died" OR NOT section MATCHES "\n    openblas +[^\n]*libopenblas.so.0\n")
        message(FATAL_ERROR "crash: only the provider that dies is not available")
    endif()
    section_of(sparse.ilp64)
    expect_has("${section}" "Active provider: reference  (built in)\n")

elseif(MODE STREQUAL "usage")
    foreach(_case IN ITEMS "0|usage: blasius <command>|--help" "0|usage: blasius info|info;--help" "0|usage: blasius bench|bench;--help"
                           "0|blasius [0-9]+\\.[0-9]+\\.[0-9]+(-dev)?\n$|--version" "2|usage: blasius <command>|"
                           "2|unknown command 'nope'|nope" "2|python -m blasius run|run;app.py" "2|unknown argument '--nope'|info;--nope"
                           "2|blasius bench: unknown argument '--nope'|bench;--nope")
        string(REGEX MATCH "^([^|]*)\\|([^|]*)\\|(.*)$" _ "${_case}")
        set(_rc "${CMAKE_MATCH_1}")
        set(_pattern "${CMAKE_MATCH_2}")
        run("" ${BLASIUS} ${CMAKE_MATCH_3})
        if(NOT rc EQUAL _rc OR NOT "${out}${err}" MATCHES "${_pattern}")
            message(FATAL_ERROR "usage: '${CMAKE_MATCH_3}' must exit ${_rc} and print '${_pattern}'")
        endif()
        # Help that was asked for goes to stdout, errors to stderr.
        if((_rc EQUAL 0 AND NOT err STREQUAL "") OR (_rc EQUAL 2 AND NOT out STREQUAL ""))
            message(FATAL_ERROR "usage: '${CMAKE_MATCH_3}' wrote to the wrong stream")
        endif()
    endforeach()

else()
    message(FATAL_ERROR "info_e2e.cmake: unknown MODE '${MODE}'")
endif()

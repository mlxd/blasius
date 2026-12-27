# SPDX-License-Identifier: Apache-2.0
#
# blasius bench end to end, run with cmake -P:
#
#   -DBENCH=<blasius> -DFAKE=<fake, plain names> -DFAKE64=<fake, plain + _64>
#   -DWORK=<scratch dir> -DMODE=<smoke|rank|threads|write>
#   -DLIBDIR=<directory of libblasius> (write: the default target it must not touch)
#
# The fakes (bench_fake_provider.cpp) are copied into a fake filesystem under
# each word's file name: $MKLROOT/lib/libmkl_rt.so.3, $AOCL_ROOT/lib_LP64/
# libflame.so and libopenblas.so.0 on LD_LIBRARY_PATH. Every run clears the
# BLASIUS_* and thread variables it inherits, so the outcome doesn't depend on
# the caller's environment.
#
#   smoke    both widths at minimal sizes against the real Shipped baseline
#            and the fakes (macOS: Accelerate): it runs, prints each width
#            and the config lines.
#   rank     fakes of known speed, with the fake openblas as the Baseline
#            provider and auto_order = aocl,mkl as the table: the 5% rule,
#            table order on a tie, and a provider slower than the Baseline
#            provider dropped.
#   threads  each provider ran in its own process, with its family's thread
#            variable set, as the fakes report.
#   write    --write=PATH replaces only the provider and auto_order lines;
#            without --write no file changes; a read-only target fails and
#            prints the lines.

foreach(_v IN ITEMS BENCH FAKE FAKE64 WORK MODE)
    if(NOT DEFINED ${_v})
        message(FATAL_ERROR "bench_e2e.cmake: -D${_v}= is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/mklroot/lib" "${WORK}/aocl/lib_LP64" "${WORK}/armpl/lib" "${WORK}/ld")
file(COPY_FILE "${FAKE64}" "${WORK}/mklroot/lib/libmkl_rt.so.3")
file(COPY_FILE "${FAKE}" "${WORK}/aocl/lib_LP64/libflame.so")
file(COPY_FILE "${FAKE}" "${WORK}/armpl/lib/libarmpl_lp64_mp.so")
file(COPY_FILE "${FAKE}" "${WORK}/armpl/lib/libarmpl_ilp64_mp.so") # ArmPL has plain names in both widths
file(COPY_FILE "${FAKE}" "${WORK}/ld/libopenblas.so.0")

# Run the bench in a clean environment plus `extra_env` (NAME=VALUE items);
# sets bench_rc, bench_out (stdout) and bench_err (stderr).
function(run_bench extra_env)
    set(_unset)
    foreach(_name IN ITEMS BLASIUS_CONFIG BLASIUS_LOG BLASIUS_DENSE_PROVIDER BLASIUS_DENSE_ALL_PROVIDER
                           BLASIUS_DENSE_LP64_PROVIDER BLASIUS_DENSE_ILP64_PROVIDER BLASIUS_DENSE_BASELINE
                           BLASIUS_DENSE_LP64_BASELINE BLASIUS_DENSE_ILP64_BASELINE BLASIUS_DENSE_ALL_BASELINE
                           BLASIUS_DENSE_AUTO_ORDER BLASIUS_DENSE_ALL_AUTO_ORDER BLASIUS_DENSE_LP64_AUTO_ORDER
                           BLASIUS_DENSE_ILP64_AUTO_ORDER BLASIUS_THREADS BLASIUS_BLAS_LIB BLASIUS_INDEX_WIDTH
                           OPENBLAS_NUM_THREADS MKL_NUM_THREADS OMP_NUM_THREADS AOCL_ROOT MKLROOT ARMPL_LIBRARIES
                           BENCH_FAKE_REPORT BENCH_FAKE_US_MKL BENCH_FAKE_US_AOCL BENCH_FAKE_US_OPENBLAS)
        list(APPEND _unset --unset=${_name})
    endforeach()
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E env ${_unset}
                MKLROOT=${WORK}/mklroot AOCL_ROOT=${WORK}/aocl ARMPL_DIR=${WORK}/armpl "LD_LIBRARY_PATH=${WORK}/ld:$ENV{LD_LIBRARY_PATH}"
                ${extra_env} "${BENCH}" bench ${ARGN}
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    message(STATUS "blasius bench ${ARGN} -> ${_rc}\n${_out}${_err}")
    # Clang's function-type check (UBSan `function`) stays recoverable in the asan preset, because
    # the gcc-built package checks take the preset's flags and gcc rejects
    # -fno-sanitize-recover=function. So a report only prints, and this is where it fails the test.
    # The bench calls the ILP64 exports through pointers typed by the public header: a report means
    # libblasius defines them with another type than the header declares.
    if("${_out}${_err}" MATCHES "runtime error: call to function[^\n]*")
        message(FATAL_ERROR "UBSan function-type report from blasius bench ${ARGN}: ${CMAKE_MATCH_0}")
    endif()
    set(bench_rc "${_rc}" PARENT_SCOPE)
    set(bench_out "${_out}" PARENT_SCOPE)
    set(bench_err "${_err}" PARENT_SCOPE)
endfunction()

# Fail unless `text` contains `needle` (a plain string).
function(expect_has text needle what)
    string(FIND "${text}" "${needle}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "${what}: expected to find '${needle}'")
    endif()
endfunction()

# Fail unless the run's config lines give `order` (a quoted, comma-separated
# list as written, e.g. "mkl", "aocl") for dense.lp64.
function(expect_order order what)
    expect_has("${bench_out}" "dense.lp64.auto_order = [${order}]" "${what}")
endfunction()

set(_fast --routines dgemm,dgetrf --sizes 8 --widths lp64 --providers aocl,mkl --budget 3)
# The fake openblas is the Baseline provider; aocl then mkl is the table.
set(_fake_base BLASIUS_DENSE_LP64_BASELINE=openblas BLASIUS_DENSE_LP64_AUTO_ORDER=aocl,mkl)

if(MODE STREQUAL "smoke")
    # macOS has no preset for the words of the fakes; Accelerate is always there.
    set(_words mkl,aocl,openblas)
    set(_found "libmkl_rt.so.3")
    if(APPLE)
        set(_words accelerate)
        set(_found "Accelerate")
    elseif(PROCESSOR MATCHES "^(aarch64|arm64)$")
        set(_words armpl,openblas)
        set(_found "libarmpl_lp64_mp.so")
    endif()
    string(TIMESTAMP _t0 "%s")
    run_bench("" --sizes 8,16 --budget 2 --providers ${_words})
    string(TIMESTAMP _t1 "%s")
    if(NOT bench_rc EQUAL 0)
        message(FATAL_ERROR "smoke: blasius bench failed (${bench_rc})")
    endif()
    foreach(_needle IN ITEMS "dense.lp64\n" "dense.ilp64\n" "shipped-baseline" "(Baseline provider)" "${_found}"
                             "Config lines (blasius.toml):" "dense.lp64.provider = \"auto\"" "dense.ilp64.provider = \"auto\"")
        expect_has("${bench_out}" "${_needle}" "smoke")
    endforeach()
    math(EXPR _secs "${_t1} - ${_t0}")
    message(STATUS "smoke took about ${_secs} s")

elseif(MODE STREQUAL "rank")
    # mkl is 20% faster than aocl: it outranks it although the table puts aocl first.
    run_bench("${_fake_base};BENCH_FAKE_US_OPENBLAS=2000;BENCH_FAKE_US_AOCL=1200;BENCH_FAKE_US_MKL=1000" ${_fast})
    expect_order("\"mkl\", \"aocl\"" "rank: a 20% faster provider outranks the table")
    # 2% apart is a tie: the table order (aocl, mkl) holds.
    run_bench("${_fake_base};BENCH_FAKE_US_OPENBLAS=2000;BENCH_FAKE_US_AOCL=1020;BENCH_FAKE_US_MKL=1000" ${_fast})
    expect_order("\"aocl\", \"mkl\"" "rank: within 5% the table order holds")
    # aocl is slower than the Baseline provider: dropped.
    run_bench("${_fake_base};BENCH_FAKE_US_OPENBLAS=2000;BENCH_FAKE_US_AOCL=3000;BENCH_FAKE_US_MKL=1000" ${_fast})
    expect_order("\"mkl\"" "rank: a provider slower than the Baseline provider is dropped")
    expect_has("${bench_out}" "(dropped: not above the Baseline provider)" "rank: the table marks the dropped provider")
    if(NOT bench_rc EQUAL 0)
        message(FATAL_ERROR "rank: blasius bench failed (${bench_rc})")
    endif()

elseif(MODE STREQUAL "threads")
    set(_report "${WORK}/report.txt")
    run_bench("${_fake_base};BENCH_FAKE_REPORT=${_report}" ${_fast} --threads 3)
    if(NOT bench_rc EQUAL 0)
        message(FATAL_ERROR "threads: blasius bench failed (${bench_rc})")
    endif()
    file(STRINGS "${_report}" _lines)
    list(LENGTH _lines _n)
    if(NOT _n EQUAL 6)
        message(FATAL_ERROR "threads: expected two loads per provider, a load check and the timed run, in separate processes (6: openblas, aocl, mkl), got ${_n}:\n${_lines}")
    endif()
    set(_pids)
    foreach(_line IN LISTS _lines)
        string(REGEX MATCH "pid=([0-9]+)" _ "${_line}")
        list(APPEND _pids ${CMAKE_MATCH_1})
    endforeach()
    list(REMOVE_DUPLICATES _pids)
    list(LENGTH _pids _np)
    if(NOT _np EQUAL 6)
        message(FATAL_ERROR "threads: each provider run must be its own process (6 pids); pids: ${_pids}")
    endif()
    # Each family's variable, and only that one: OpenBLAS pthreads and MKL are
    # pinned; AOCL has no variable mapped and keeps its own default.
    set(_want_openblas "^openblas pid=[0-9]+ OPENBLAS_NUM_THREADS=3 MKL_NUM_THREADS=- OMP_NUM_THREADS=-$")
    set(_want_mkl "^mkl pid=[0-9]+ OPENBLAS_NUM_THREADS=- MKL_NUM_THREADS=3 OMP_NUM_THREADS=-$")
    set(_want_aocl "^aocl pid=[0-9]+ OPENBLAS_NUM_THREADS=- MKL_NUM_THREADS=- OMP_NUM_THREADS=-$")
    foreach(_word IN ITEMS openblas mkl aocl)
        set(_seen 0)
        foreach(_line IN LISTS _lines)
            if(_line MATCHES "^${_word} ")
                math(EXPR _seen "${_seen} + 1")
                if(NOT _line MATCHES "${_want_${_word}}")
                    message(FATAL_ERROR "threads: '${_line}' does not match '${_want_${_word}}'")
                endif()
            endif()
        endforeach()
        if(NOT _seen EQUAL 2)
            message(FATAL_ERROR "threads: expected 2 report lines for ${_word}, got ${_seen}:\n${_lines}")
        endif()
    endforeach()
    expect_has("${bench_out}" "MKL_NUM_THREADS=3" "threads: the table shows the pinned count")
    expect_has("${bench_out}" "own default (not pinned)" "threads: the table says AOCL is not pinned")

elseif(MODE STREQUAL "write")
    set(_speeds "${_fake_base};BENCH_FAKE_US_OPENBLAS=2000;BENCH_FAKE_US_AOCL=1200;BENCH_FAKE_US_MKL=1000")
    set(_conf "${WORK}/etc/blasius.toml")
    set(_before "# Site configuration\n\nthreads = 4   # pinned by the admin\ndense.lp64.provider  =  'openblas'   # was this\nsparse.provider = \"reference\"\n# the order\ndense.lp64.auto_order = [\"netlib\"]\nlog = \"warning\"\n")
    set(_after "# Site configuration\n\nthreads = 4   # pinned by the admin\ndense.lp64.provider  =  \"auto\"   # was this\nsparse.provider = \"reference\"\n# the order\ndense.lp64.auto_order = [\"mkl\", \"aocl\"]\nlog = \"warning\"\n")

    # Without --write nothing changes, and the default target is left alone.
    set(_default "${LIBDIR}/../etc/blasius/blasius.toml")
    set(_default_before "<none>")
    if(EXISTS "${_default}")
        file(READ "${_default}" _default_before)
    endif()
    file(WRITE "${_conf}" "${_before}")
    run_bench("${_speeds}" ${_fast})
    file(READ "${_conf}" _got)
    if(NOT bench_rc EQUAL 0 OR NOT _got STREQUAL _before)
        message(FATAL_ERROR "write: without --write the file must not change (rc ${bench_rc})")
    endif()
    set(_default_after "<none>")
    if(EXISTS "${_default}")
        file(READ "${_default}" _default_after)
    endif()
    if(NOT _default_after STREQUAL _default_before)
        message(FATAL_ERROR "write: without --write the default target ${_default} must not change")
    endif()
    expect_has("${bench_out}" "dense.lp64.auto_order = [\"mkl\", \"aocl\"]" "write: the lines are printed")

    # --write=PATH: only the provider and auto_order lines change.
    run_bench("${_speeds}" ${_fast} "--write=${_conf}")
    file(READ "${_conf}" _got)
    if(NOT bench_rc EQUAL 0)
        message(FATAL_ERROR "write: --write=PATH failed (${bench_rc})")
    endif()
    if(NOT _got STREQUAL _after)
        message(FATAL_ERROR "write: expected\n${_after}\ngot\n${_got}")
    endif()

    # A file that does not exist yet is created with just the lines.
    run_bench("${_speeds}" ${_fast} "--write=${WORK}/new/blasius.toml")
    file(READ "${WORK}/new/blasius.toml" _got)
    if(NOT _got STREQUAL "dense.lp64.provider = \"auto\"\ndense.lp64.auto_order = [\"mkl\", \"aocl\"]\n")
        message(FATAL_ERROR "write: a new file holds just the lines, got\n${_got}")
    endif()

    # A read-only target: --write fails, prints the lines, and the file keeps its bytes.
    file(WRITE "${_conf}" "${_before}")
    file(CHMOD "${_conf}" PERMISSIONS OWNER_READ GROUP_READ WORLD_READ)
    execute_process(COMMAND id -u OUTPUT_VARIABLE _uid OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(_uid STREQUAL "0")
        message(STATUS "write: running as root, which can write a read-only file; read-only case not checked")
    else()
        run_bench("${_speeds}" ${_fast} "--write=${_conf}")
        file(READ "${_conf}" _got)
        if(bench_rc EQUAL 0 OR NOT _got STREQUAL _before)
            message(FATAL_ERROR "write: a read-only target must fail and keep its bytes (rc ${bench_rc})")
        endif()
        expect_has("${bench_err}" "Add these lines to it by hand" "write: read-only")
        expect_has("${bench_err}" "dense.lp64.auto_order = [\"mkl\", \"aocl\"]" "write: read-only prints the lines")
    endif()
    file(CHMOD "${_conf}" PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)

else()
    message(FATAL_ERROR "bench_e2e.cmake: unknown MODE '${MODE}'")
endif()

# SPDX-License-Identifier: Apache-2.0
#
# BLASIUS_PIN_TABLE_HASH: the hash of the generated tables the per-slot pinned-entry source is
# compiled from (ADR 0005). A runtime pin library reports it, with the full BLASius
# version, and libblasius accepts the library only when both equal its own: the exact-build check.
#
# One slot holds the entries of both Surfaces, so the hash covers three generated files: the CBLAS
# and the LAPACKE table, whose routines lapacke_pinned_slot.hpp walks (through the dense routine
# enumeration), and dense_signatures.hpp, which gives each pinned entry its C function type. It is
# the SHA-256 of the three files' SHA-256 digests in that order, as lowercase hex.
#
# blasius_pin_table_hash(<out-var> [INCLUDE_DIR <dir>] [SIGNATURES <file>]) sets <out-var> and makes
# a change to any of the three re-run the configure, so a stale hash can't outlive the tables it
# describes. INCLUDE_DIR is the directory holding the two tables: the build's generated ones (the
# default), or an installed package's. SIGNATURES is dense_signatures.hpp: the build's (the
# default), or the one installed with the pin library sources.
# blasius_add_adapter_pin_library() hashes the installed files it will compile against. They are the
# build's files, so the hashes agree.

function(blasius_pin_table_hash out)
    cmake_parse_arguments(PARSE_ARGV 1 H "" "INCLUDE_DIR;SIGNATURES" "")
    if(NOT H_INCLUDE_DIR)
        set(H_INCLUDE_DIR ${BLASIUS_GENERATED_DIR}/include/blasius)
    endif()
    if(NOT H_SIGNATURES)
        set(H_SIGNATURES ${BLASIUS_GENERATED_DIR}/src/mgr/generated/dense_signatures.hpp)
    endif()
    set(_tables ${H_INCLUDE_DIR}/cblas_functions.inc ${H_INCLUDE_DIR}/lapacke_functions.inc ${H_SIGNATURES})
    set(_digests "")
    foreach(_table IN LISTS _tables)
        file(SHA256 ${_table} _digest)
        string(APPEND _digests "${_digest}\n")
    endforeach()
    string(SHA256 _hash "${_digests}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_tables})
    set(${out} ${_hash} PARENT_SCOPE)
endfunction()

# SPDX-License-Identifier: Apache-2.0
#
# Asserts each rule behind presets/generated/cells.json against hand-picked cells
# Needs no Python.
#
#   cmake -DCELLS=<cells.json> -DHELPER=<cmake/BlasiusCells.cmake> -P test_cells.cmake

include("${HELPER}")

set(failures 0)

function(expect_eq what actual expected)
  if(NOT "${actual}" STREQUAL "${expected}")
    message(SEND_ERROR "FAIL ${what}: got '${actual}', expected '${expected}'")
  endif()
endfunction()

function(expect_in what item)
  list(FIND ARGN "${item}" at)
  if(at EQUAL -1)
    message(SEND_ERROR "FAIL ${what}: '${item}' not in [${ARGN}]")
  endif()
endfunction()

function(expect_not_in what item)
  list(FIND ARGN "${item}" at)
  if(NOT at EQUAL -1)
    message(SEND_ERROR "FAIL ${what}: '${item}' unexpectedly in [${ARGN}]")
  endif()
endfunction()

# A cell is unsupported because of exactly this rule.
function(expect_rejected id rule)
  blasius_cell_field("${CELLS}" "${id}" status status)
  expect_eq("${id} status" "${status}" "unsupported")
  blasius_cell_list("${CELLS}" "${id}" rules rules)
  expect_in("${id} rules" "${rule}" ${rules})
endfunction()

function(expect_status id want)
  blasius_cell_field("${CELLS}" "${id}" status status)
  expect_eq("${id} status" "${status}" "${want}")
endfunction()

# --- rule: static link needs a .a -------------------------------------------
# scipy-openblas wheels delete their static archives; Accelerate has none.
expect_rejected("linux-x86_64/scipy_openblas/lp64/prefixed/static-link" static-needs-archive)
expect_rejected("macos-arm64/accelerate/ilp64/compat/static-link" static-needs-archive)
expect_status("linux-x86_64/armpl/lp64/prefixed/static-link" "") # armpl is not offered on x86_64: no such cell
# ArmPL, MKL and AOCL ship .a files.
expect_status("linux-aarch64/armpl/lp64/prefixed/static-link" supported)
expect_status("linux-x86_64/mkl/ilp64/compat/static-link" supported)
expect_status("linux-x86_64/aocl/lp64/prefixed/static-link" supported)

# --- rule: every other mode needs a shared artifact ---------------------------
expect_status("linux-x86_64/mkl/lp64/prefixed/runtime-load" supported)
expect_rejected("macos-arm64/openblas/ilp64/prefixed/runtime-load" no-width-on-platform)

# --- rule: compat and compat64 never share a link ------------------------------
blasius_cell_list("${CELLS}" "linux-x86_64/mkl/lp64/compat/runtime-load" conflicts_with c1)
expect_eq("compat conflicts" "${c1}" "compat64")
blasius_cell_list("${CELLS}" "linux-x86_64/mkl/ilp64/compat64/runtime-load" conflicts_with c2)
expect_in("compat64 conflicts" compat ${c2})
blasius_cell_list("${CELLS}" "linux-x86_64/mkl/lp64/prefixed/runtime-load" conflicts_with c3)
expect_eq("prefixed has no conflicts" "${c3}" "")
file(READ "${CELLS}" doc)
string(JSON conflict GET "${doc}" link_conflicts 0 kinds 0)
expect_eq("link_conflicts[0] kind a" "${conflict}" "compat")
string(JSON conflict GET "${doc}" link_conflicts 0 kinds 1)
expect_eq("link_conflicts[0] kind b" "${conflict}" "compat64")
string(JSON rule GET "${doc}" link_conflicts 0 rule)
expect_eq("link_conflicts[0] rule" "${rule}" "compat-compat64-exclusive")

# --- rule: override has no unsuffixed ILP64 ------------------------------------
# No override variant serves unsuffixed 64-bit names, so override never shares a
# link with compat64. Override x ilp64 (its _64 names) is an ordinary cell.
blasius_cell_list("${CELLS}" "linux-x86_64/mkl/ilp64/override/runtime-load" conflicts_with o1)
expect_eq("override conflicts" "${o1}" "compat64")
expect_in("compat64 conflicts with override" override ${c2})
string(JSON conflict GET "${doc}" link_conflicts 1 kinds 0)
expect_eq("link_conflicts[1] kind a" "${conflict}" "override")
string(JSON conflict GET "${doc}" link_conflicts 1 kinds 1)
expect_eq("link_conflicts[1] kind b" "${conflict}" "compat64")
string(JSON rule GET "${doc}" link_conflicts 1 rule)
expect_eq("link_conflicts[1] rule" "${rule}" "override-no-unsuffixed-ilp64")
expect_status("linux-x86_64/mkl/ilp64/override/runtime-load" supported)
expect_status("linux-x86_64/mkl/lp64/override/runtime-load" supported)
expect_status("linux-x86_64/mkl/ilp64/compat64/runtime-load" supported)
# There is no third width: compat64 is the unsuffixed-ILP64 kind, and has no LP64 cell.
expect_status("linux-x86_64/mkl/lp64/compat64/runtime-load" "")

# --- rule: preload global is not offered on Apple ------------------------------
expect_rejected("macos-arm64/armpl/lp64/prefixed/preload-global" preload-global-not-apple)
expect_rejected("macos-x86_64/accelerate/lp64/override/preload-global" preload-global-not-apple)
expect_status("macos-arm64/armpl/lp64/prefixed/preload-named" supported)
expect_status("linux-aarch64/armpl/lp64/prefixed/preload-global" supported)

# --- rule: zero-cost mangled Bypass needs the provider's header -------------------
# Accelerate (ACCELERATE_NEW_LAPACK) ships one; the Shipped baseline does not.
expect_status("macos-arm64/accelerate/lp64/direct/dynamic-link" supported)
expect_rejected("linux-x86_64/shipped_baseline/lp64/direct/dynamic-link" mangled-bypass-needs-header)
# MKL's shared ILP64 names carry _64, its static ILP64 library is unmangled.
expect_rejected("linux-x86_64/mkl/ilp64/direct/dynamic-link" mangled-bypass-needs-header)
expect_status("linux-x86_64/mkl/ilp64/direct/static-link" supported)
# Plain names need no header.
expect_status("linux-x86_64/mkl/lp64/direct/dynamic-link" supported)
# A direct Consumer binds at link time, never at run time or by preload.
expect_rejected("linux-x86_64/mkl/lp64/direct/runtime-load" direct-needs-link-time-binding)
expect_rejected("linux-x86_64/mkl/lp64/direct/preload-named" direct-needs-link-time-binding)

# --- rule: MKL dynamic ILP64 needs >= 2022.2 -------------------------------------
blasius_cell_list("${CELLS}" "linux-x86_64/mkl/ilp64/prefixed/dynamic-link" requires r1)
expect_eq("mkl ilp64 dynamic requires" "${r1}" "mkl>=2022.2.0")
blasius_cell_list("${CELLS}" "linux-x86_64/mkl/ilp64/prefixed/runtime-load" requires r2)
expect_eq("mkl ilp64 runtime-load requires" "${r2}" "mkl>=2022.2.0")
blasius_cell_list("${CELLS}" "linux-x86_64/mkl/ilp64/prefixed/static-link" requires r3)
expect_eq("mkl ilp64 static has no floor" "${r3}" "")
blasius_cell_list("${CELLS}" "linux-x86_64/mkl/lp64/prefixed/dynamic-link" requires r4)
expect_eq("mkl lp64 has no floor" "${r4}" "")
# Accelerate needs macOS 15.
blasius_cell_list("${CELLS}" "macos-arm64/accelerate/ilp64/prefixed/dynamic-link" requires r5)
expect_eq("accelerate requires" "${r5}" "macos>=15.0")

# --- licence rule facts (docs/PROVIDERS.md 4.1) ----------------------------------------
# scipy-openblas is excluded where its bundled libgfortran needs libquadmath, with
# the libquadmath reason, and supported on linux-aarch64.
foreach(plat linux-x86_64 macos-arm64 macos-x86_64)
  expect_status("${plat}/scipy_openblas/lp64/prefixed/runtime-load" excluded)
  expect_status("${plat}/scipy_openblas/ilp64/prefixed/dynamic-link" excluded)
  blasius_cell_field("${CELLS}" "${plat}/scipy_openblas/lp64/prefixed/runtime-load" exclusion ex)
  expect_eq("scipy exclusion id on ${plat}" "${ex}" "scipy-openblas-libquadmath")
endforeach()
expect_status("linux-aarch64/scipy_openblas/lp64/prefixed/runtime-load" supported)
# System OpenBLAS and netlib are supported with a libgfortran floor of GCC 13.
expect_status("linux-x86_64/openblas/ilp64/prefixed/runtime-load" supported)
foreach(id linux-x86_64/openblas/lp64/prefixed/runtime-load linux-x86_64/netlib/lp64/prefixed/runtime-load
           linux-aarch64/openblas/lp64/prefixed/runtime-load macos-arm64/openblas/lp64/prefixed/runtime-load)
  blasius_cell_list("${CELLS}" "${id}" requires fl)
  expect_eq("libgfortran floor of ${id}" "${fl}" "libgfortran>=13")
endforeach()

# --- unverified facts flag their cells --------------------------------------------
blasius_cell_field("${CELLS}" "linux-x86_64/mkl/lp64/prefixed/static-link" unverified u1)
expect_eq("mkl lp64 static unverified" "${u1}" "ON")
blasius_cell_field("${CELLS}" "linux-x86_64/mkl/ilp64/prefixed/static-link" unverified u2)
expect_eq("mkl ilp64 static verified" "${u2}" "")

# --- refusals: same names in both widths, LLVM with Intel OpenMP ---------------------
blasius_cells_refusal_applies("${CELLS}" same-names-both-widths linux-x86_64 sn)
expect_in("same-names linux-x86_64" aocl ${sn})
expect_in("same-names linux-x86_64" openblas ${sn})
expect_not_in("same-names linux-x86_64" mkl ${sn})
expect_not_in("same-names linux-x86_64" accelerate ${sn})
blasius_cells_refusal_applies("${CELLS}" same-names-both-widths linux-aarch64 sn2)
expect_in("same-names linux-aarch64" armpl ${sn2})
blasius_cells_refusal_applies("${CELLS}" openmp-llvm-with-intel linux-x86_64 om)
# The Shipped baseline's openmp variant built with clang links libomp.
expect_eq("llvm+intel pairs" "${om}" "mkl+shipped_baseline;aocl+mkl")

# --- counts and indexes agree -------------------------------------------------------
blasius_cells_select(sup FILE "${CELLS}" STATUS supported)
list(LENGTH sup n_sup)
string(JSON counted GET "${doc}" counts supported)
expect_eq("counts.supported" "${n_sup}" "${counted}")
string(JSON n_cells LENGTH "${doc}" cells)
string(JSON c_pending ERROR_VARIABLE _e GET "${doc}" counts pending)
if(_e)
  set(c_pending 0)
endif()
string(JSON c_excl ERROR_VARIABLE _e GET "${doc}" counts excluded)
if(_e)
  set(c_excl 0)
endif()
string(JSON c_unsup GET "${doc}" counts unsupported)
math(EXPR sum "${counted} + ${c_pending} + ${c_excl} + ${c_unsup}")
expect_eq("cells total" "${n_cells}" "${sum}")

# --- helper filters ----------------------------------------------------------------
blasius_cells_select(aocl_cells FILE "${CELLS}" STATUS supported PLATFORM linux-x86_64 PROVIDER aocl)
list(LENGTH aocl_cells n_aocl)
if(n_aocl EQUAL 0)
  message(SEND_ERROR "FAIL select: no supported aocl cells")
endif()
foreach(id IN LISTS aocl_cells)
  if(NOT id MATCHES "^linux-x86_64/aocl/")
    message(SEND_ERROR "FAIL select: ${id} escaped the filters")
  endif()
endforeach()
blasius_cells_select(none FILE "${CELLS}" STATUS supported PLATFORM macos-arm64 PROVIDER aocl)
expect_eq("aocl is not on macOS" "${none}" "")

message(STATUS "cells.json rules checked against ${n_cells} cells")

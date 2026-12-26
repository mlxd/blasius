# SPDX-License-Identifier: Apache-2.0
#
# BLASIUS_HAVE_FORTRAN_NAMES: can this target have the Fortran entry points
# (blasius_dgemm_, blasius_dgemm_64_)? They are assembler trampolines
# (src/mgr/fortran_trampolines.S), written for ELF and Mach-O on 64-bit x86_64
# and aarch64. Everywhere else libblasius is built without them and the
# plain-name archives (src/compat) are not offered.
include(CheckCXXSourceCompiles)
check_cxx_source_compiles([=[
#if !(defined(__ELF__) || defined(__APPLE__)) || !defined(__LP64__) || !(defined(__x86_64__) || defined(__aarch64__))
#error "no Fortran trampolines for this target"
#endif
int main() { return 0; }
]=] BLASIUS_HAVE_FORTRAN_NAMES)
if(BLASIUS_HAVE_FORTRAN_NAMES)
    enable_language(ASM)
else()
    message(STATUS "BLASius: no Fortran entry points on this target (they need ELF or Mach-O on x86_64 or aarch64)")
endif()

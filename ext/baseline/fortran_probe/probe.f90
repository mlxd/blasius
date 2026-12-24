! SPDX-License-Identifier: Apache-2.0
!
! Fortran runtime probe (lgpl_deps.cmake): links like the Fortran-flavour
! baseline does. Concatenating assumed-length strings calls the Fortran
! runtime (gfortran: _gfortran_concat_string, which the baseline imports
! too), so the probe needs the runtime library even under --as-needed.
subroutine blasius_fortran_probe(a, b, c)
    character(len=*), intent(in) :: a, b
    character(len=*), intent(out) :: c
    c = a // b
end subroutine blasius_fortran_probe

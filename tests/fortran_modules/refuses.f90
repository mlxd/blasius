! SPDX-License-Identifier: Apache-2.0
! A failure without stat ends the program. Usage: refuses provider|shapes|singular|fine
program refuses
  use blasius
  implicit none
  character(len=8) :: which
  real(kind(1d0)) :: a(2, 2), b(2, 2), c(3, 3)

  a = 0
  b = 1
  c = 0
  call get_command_argument(1, which)
  select case (which)
  case ('provider')
    call blasius_set_provider(BLASIUS_DENSE_ALL, 'openblas,nonsense=1')
  case ('shapes')
    call gemm(a, b, c)
  case ('singular')
    call gesv(a, b)
  case ('fine')
    call gemm(a, b, a)
  end select
  print '(a)', 'still running'
end program refuses

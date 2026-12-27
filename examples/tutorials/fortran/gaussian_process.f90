! SPDX-License-Identifier: Apache-2.0
!
! A smooth curve with error bars through noisy points, on BLASius.
!
! Gaussian process regression: from 400 noisy measurements of a curve we work out the curve at five
! new points, and how sure we are at each. docs/tutorials/fortran.md goes through it, and shows how
! to build and run it.
program gaussian_process
  use blasius_config, only: blasius_get_slot_info, blasius_slot_info, BLASIUS_DENSE_LP64
  implicit none
  external :: dpotrf, dtrsm, dgemv

  integer, parameter :: dp = kind(1d0), n = 400, m = 5
  real(dp) :: x(n), y(n), k(n, n), new(m), v(n, m), mean(m), error(m)
  type(blasius_slot_info) :: info
  integer :: i, failed

  ! 400 measurements of sin(x), each a little off.
  x = [(10._dp*i/(n - 1), i=0, n - 1)]
  y = sin(x) + 0.1_dp*cos(37*x)

  ! Every point against every other one. The 0.01 says how noisy the measurements are.
  k = kernel(x, x)
  do i = 1, n
    k(i, i) = k(i, i) + 0.01_dp
  end do

  ! Find the weights for which k times the weights is y. L takes the place of k, and the weights
  ! that of y.
  call dpotrf('L', n, k, n, failed)
  if (failed /= 0) error stop 'The Cholesky factorisation failed. More noise on the diagonal helps.'
  call dtrsm('L', 'L', 'N', 'N', n, 1, 1._dp, k, n, y, n)
  call dtrsm('L', 'L', 'T', 'N', n, 1, 1._dp, k, n, y, n)

  ! The curve and its error bars at five new points.
  new = [0.5_dp, 2.5_dp, 5._dp, 7.5_dp, 9.5_dp]
  v = kernel(x, new)
  call dgemv('T', n, m, 1._dp, v, n, y, 1, 0._dp, mean, 1)
  call dtrsm('L', 'L', 'N', 'N', n, m, 1._dp, k, n, v, n)
  error = 2*sqrt(1 - sum(v**2, dim=1))

  print '(a)', '     x   sin(x)    curve  error bar'
  do i = 1, m
    print '(f6.4, 2x, f7.4, 2x, f7.4, 5x, f6.4)', new(i), sin(new(i)), mean(i), error(i)
  end do

  ! Ask BLASius which library did the work.
  call blasius_get_slot_info(BLASIUS_DENSE_LP64, info)
  print '(2a)', 'BLASius used ', info%provider_name

contains

  ! How alike the points of a and b are: 1 at the same place, less further away.
  pure function kernel(a, b) result(alike)
    real(dp), intent(in) :: a(:), b(:)
    real(dp) :: alike(size(a), size(b))
    integer :: j

    do j = 1, size(b)
      alike(:, j) = exp(-(a - b(j))**2/2)
    end do
  end function kernel

end program gaussian_process

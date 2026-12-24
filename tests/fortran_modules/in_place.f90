! SPDX-License-Identifier: Apache-2.0
! Which arrays gemm passes where they are. The program defines the C routines itself, so the calls
! come here and not to libblasius.
module spy
  use, intrinsic :: iso_c_binding, only: c_double, c_int, c_int64_t, c_intptr_t
  implicit none
  public
  integer(c_intptr_t) :: at(3)
  integer(c_int64_t) :: leading(3)

contains

  subroutine narrow(order, transa, transb, m, n, k, alpha, a, lda, b, ldb, beta, c, ldc) bind(c, name="blasius_cblas_dgemm")
    integer(c_int), value :: order, transa, transb, m, n, k, lda, ldb, ldc
    real(c_double), value :: alpha, beta
    integer(c_intptr_t), value :: a, b, c

    at = [a, b, c]
    leading = [lda, ldb, ldc]
    if (.false.) print *, order, transa, transb, m, n, k, alpha, beta
  end subroutine narrow

  subroutine wide(order, transa, transb, m, n, k, alpha, a, lda, b, ldb, beta, c, ldc) bind(c, name="blasius_cblas_dgemm_64")
    integer(c_int), value :: order, transa, transb
    integer(c_int64_t), value :: m, n, k, lda, ldb, ldc
    real(c_double), value :: alpha, beta
    integer(c_intptr_t), value :: a, b, c

    at = [a, b, c]
    leading = [lda, ldb, ldc]
    if (.false.) print *, order, transa, transb, m, n, k, alpha, beta
  end subroutine wide
end module spy

program in_place
  use blasius, only: gemm
  use spy
  use, intrinsic :: iso_c_binding, only: c_loc
  implicit none
  real(c_double), target :: a(10, 8), b(10, 8), c(10, 8)

  a = 0
  b = 0
  c = 0
  call gemm(a(1:8, :), b(3:10, :), c(2:9, :))
  call expect(all(at == [address(a(1, 1)), address(b(3, 1)), address(c(2, 1))]), 'contiguous columns')
  call expect(all(leading == 10), 'their leading dimension')
  call gemm(a(1:2, 1:8:4), b(1:2, 2:8:3), c(1:2, 1:6:2))
  call expect(all(at == [address(a(1, 1)), address(b(1, 2)), address(c(1, 1))]), 'every so many columns')
  call expect(all(leading == [40, 30, 20]), 'their leading dimensions')
  call gemm(a(1:8:2, 1:4), b(1:4, 4:1:-1), c(1:4, 1:4))
  call expect(at(1) /= address(a(1, 1)) .and. at(2) /= address(b(1, 4)), 'strided and backward sections are copied')
  call expect(at(3) == address(c(1, 1)) .and. all(leading == [4, 4, 10]), 'the third array is not')
  print '(a)', 'ok'

contains

  integer(c_intptr_t) function address(x)
    real(c_double), intent(in), target :: x

    address = transfer(c_loc(x), address)
  end function address

  subroutine expect(ok, what)
    logical, intent(in) :: ok
    character(len=*), intent(in) :: what

    if (ok) return
    print '(2a)', 'FAILED: ', what
    error stop 1
  end subroutine expect
end program in_place

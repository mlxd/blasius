! SPDX-License-Identifier: Apache-2.0
! Module blasius against a real provider: choose one, call it for every type, Swap to a second one
! and call that. Usage: whole_arrays <first spec> <second spec> <second library>
program whole_arrays
  use blasius
  use operations_s
  use operations_d
  use operations_c
  use operations_z
  use, intrinsic :: iso_c_binding, only: c_int, c_int64_t
  implicit none
  integer, parameter :: slot = merge(BLASIUS_DENSE_LP64, BLASIUS_DENSE_ILP64, kind(0) == c_int)
  integer, parameter :: other_slot = BLASIUS_DENSE_LP64 + BLASIUS_DENSE_ILP64 - slot
  type(blasius_slot_info) :: info
  integer(c_int64_t) :: swaps
  integer :: stat

  call blasius_get_slot_info(slot, info)
  call expect(info%active == 0 .and. len(info%provider_name) == 0, 'no provider before the first call')

  call blasius_set_threads(1)
  call blasius_set_provider(slot, argument(1))
  call check_all()
  call blasius_get_slot_info(slot, info)
  call expect(info%active == 1 .and. info%swap_count == 1, 'one provider served the calls')
  call expect(index(info%library_path, argument(3)) == 0, 'the first provider is not the second')
  swaps = info%swap_count

  call blasius_set_provider(slot, argument(2), stat)
  call expect(stat == BLASIUS_STATUS_OK, 'the Swap')
  call check_all()
  call blasius_get_slot_info(slot, info)
  call expect(info%library_path == argument(3), 'the second provider serves: '//info%library_path)
  call expect(info%swap_count == swaps + 1, 'one Swap')

  ! A failed Swap reports, and leaves the provider that serves.
  call blasius_set_provider(slot, '/nowhere/libblas.so', stat)
  call expect(stat == BLASIUS_STATUS_LIBRARY_NOT_FOUND, 'a missing library: '//blasius_status_string(stat))
  call blasius_get_slot_info(slot, info)
  call expect(info%library_path == argument(3) .and. info%swap_count == swaps + 1, 'the provider is kept')
  call expect(info%last_failure_status == stat .and. len(info%last_failure) > 0, 'the failure is on record')
  call check_all()

  ! The calls went to the Slot of the program's integers, and to no other.
  call blasius_get_slot_info(other_slot, info)
  call expect(info%active == 0, 'the other width is untouched')

  call check_configuration()
  print '(a)', 'ok'

contains

  subroutine check_all()
    call check_operations_s()
    call check_operations_d()
    call check_operations_c()
    call check_operations_z()
  end subroutine check_all

  ! Each kind of argument a setter takes.
  subroutine check_configuration()
    call blasius_set_provider(slot, 'openblas,nonsense=1', stat)
    call expect(stat == BLASIUS_STATUS_UNKNOWN_KEY, 'a Provider spec that does not parse')
    call blasius_set_provider(slot, '', stat)
    call expect(stat == BLASIUS_STATUS_INCOMPLETE_IDENTITY, 'an empty Provider spec')
    call blasius_set_provider(99, 'openblas', stat)
    call expect(stat == BLASIUS_STATUS_BAD_VALUE, 'a Slot that does not exist')
    call blasius_default_provider(slot, 'openblas', stat)
    call expect(stat == BLASIUS_STATUS_ALREADY_RESOLVED, 'a late Consumer default')
    call blasius_set_auto_order(slot, [character(len=8) :: 'openblas', 'mkl'], stat)
    call expect(stat == BLASIUS_STATUS_OK, 'a list of words')
    call blasius_set_auto_order(slot, [character(len=8) :: 'auto'], stat)
    call expect(stat == BLASIUS_STATUS_BAD_VALUE, 'a word the list cannot hold')
    call blasius_set_log('error', stat)
    call expect(stat == BLASIUS_STATUS_OK, 'a text')
    call blasius_set_on_missing(BLASIUS_ON_MISSING_ABORT, stat)
    call expect(stat == BLASIUS_STATUS_OK, 'an enumerator')
    call blasius_set_threads(-1, stat)
    call expect(stat == BLASIUS_STATUS_BAD_VALUE, 'a negative count')
    call blasius_set_num_threads(2, stat)
    call blasius_get_slot_info(slot, info)
    if (info%control_kind == BLASIUS_THREAD_CONTROL_KIND_NONE) then
      call expect(stat == BLASIUS_STATUS_UNSUPPORTED, 'a thread count for a serial provider')
    else
      call expect(stat == BLASIUS_STATUS_OK .and. blasius_get_num_threads() == 2, 'the thread count')
    end if
    call expect(index(blasius_version(), '.') > 1, 'the version')
    call expect(blasius_lapack_info_classify(BLASIUS_LAPACK_INFO_UNSERVED) == BLASIUS_LAPACK_INFO_KIND_UNSERVED, 'an info')
    call expect(blasius_lapack_info_status(BLASIUS_LAPACK_INFO_UNSERVED) == BLASIUS_STATUS_UNSERVED, 'its status')
  end subroutine check_configuration

  function argument(i) result(text)
    integer, intent(in) :: i
    character(len=:), allocatable :: text
    integer :: length

    call get_command_argument(i, length=length)
    allocate (character(len=length) :: text)
    call get_command_argument(i, text)
  end function argument

  subroutine expect(ok, what)
    logical, intent(in) :: ok
    character(len=*), intent(in) :: what

    if (ok) return
    print '(2a)', 'FAILED: ', what
    error stop 1
  end subroutine expect

end program whole_arrays

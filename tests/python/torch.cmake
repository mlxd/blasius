# SPDX-License-Identifier: Apache-2.0
#
# The optional `blasius-torch` package (python/addons/torch), included by CMakeLists.txt here:
#
#   python.torch_build        its wheel builds and is what it should be (label python)
#   python.torch_ask_<case>   when BLASius serves PyTorch, shown with a made-up module (label python)
#   torch.<version>.<case>    the package with a real PyTorch (labels slow and torch)
#
# The last group is opt-in, because PyTorch takes 1 GB:
#
#   -DBLASIUS_TEST_TORCH="/envs/a/bin/python;/envs/b/bin/python"
#
# names interpreters of environments that have PyTorch from PyPI for the CPU, NumPy and SciPy, one for
# each PyTorch version to test. Without it torch.versions reports Skipped. Nothing is installed there. torch.<version>.names is the check that a new
# version calls no other routine than those of names.txt.

set(BLASIUS_TEST_TORCH "" CACHE STRING "Python interpreters with PyTorch, NumPy and SciPy, for the `torch` tests")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    return() # the package is for this platform only
endif()

set(_torch ${CMAKE_CURRENT_SOURCE_DIR}/torch_package.py)
add_test(NAME python.torch_build COMMAND ${_pytest} ${_torch}::test_build ${_opts})
set_tests_properties(python.torch_build PROPERTIES FIXTURES_REQUIRED blasius_wheel FIXTURES_SETUP blasius_torch
                     TIMEOUT 600)
set(_torch_tests python.torch_build)
foreach(_case IN ITEMS nobody environment file program configuration_from_code late too_late_for_names says_so)
    set(_name python.torch_ask_${_case})
    add_test(NAME ${_name} COMMAND ${_pytest} "${_torch}::test_ask[ask_${_case}]" ${_opts})
    set_tests_properties(${_name} PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_torch" TIMEOUT 120)
    list(APPEND _torch_tests ${_name})
endforeach()
set_tests_properties(${_torch_tests} PROPERTIES LABELS "python;dropin" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")

if(NOT BLASIUS_TEST_TORCH)
    add_test(NAME torch.versions COMMAND ${CMAKE_COMMAND} -E echo
             "BLASIUS_SKIP: no PyTorch; name interpreters that have one with -DBLASIUS_TEST_TORCH=<python>")
    set_tests_properties(torch.versions PROPERTIES LABELS "slow;torch" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
endif()
foreach(_python IN LISTS BLASIUS_TEST_TORCH)
    execute_process(COMMAND ${_python} -I -c
                            "import importlib.metadata as m; print(m.version('torch').partition('+')[0], end='')"
                    OUTPUT_VARIABLE _version RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "BLASIUS_TEST_TORCH: ${_python} has no PyTorch")
    endif()
    set(_cases names default eager complex_dot compile export swap threads loader launcher)
    if(_version VERSION_GREATER_EQUAL 2.6) # AOTInductor packages, in their present form
        list(APPEND _cases package)
    endif()
    foreach(_case IN LISTS _cases)
        set(_name torch.${_version}.${_case})
        add_test(NAME ${_name} COMMAND ${_pytest} "${_torch}::test_with[${_case}]" ${_opts} --fixture torch=${_python})
        set_tests_properties(${_name} PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_torch" LABELS "slow;torch"
                             PROCESSORS 4 TIMEOUT 900)
    endforeach()
endforeach()

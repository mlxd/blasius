# SPDX-License-Identifier: Apache-2.0
#
# The programs of the Python tutorials (examples/tutorials/python) and the Julia demo
# (examples/tutorials/julia), and the output that docs/tutorials shows for them:
#
#   tutorials.numpy_scipy      labels `docs` and `python`, on the wheel of python.wheel_build
#   tutorials.julia            labels `docs` and `python`, on the same wheel, with the `julia` on PATH;
#                              Skipped without one
#   tutorials.jax.<version>    labels `jax` and `slow`, in the environments of tests/addons/jax
#   tutorials.torch.<version>  labels `torch` and `slow`, with the interpreters of BLASIUS_TEST_TORCH
#                              (tests/python/torch.cmake)
#
#   ctest --test-dir build/default -R '^tutorials\.'

if(NOT TARGET blasius_scipy_lp64 OR NOT EXISTS ${BLASIUS_VENV}/bin/python)
    return() # blasius.dropin is for Linux, and the wheel needs the tooling venv
endif()

set(_pytest ${BLASIUS_VENV}/bin/python ${BLASIUS_PYTEST_ARGS} -s)
set(_wheel_work ${CMAKE_BINARY_DIR}/tests/python/work)

add_test(NAME tutorials.numpy_scipy
         COMMAND ${_pytest} ${CMAKE_CURRENT_SOURCE_DIR}/check_tutorials.py --work ${_wheel_work})
set_tests_properties(tutorials.numpy_scipy PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_dropin"
                     LABELS "docs;python;dropin" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 300)

add_test(NAME tutorials.julia
         COMMAND ${_pytest} ${CMAKE_CURRENT_SOURCE_DIR}/check_julia.py --work ${_wheel_work})
set_tests_properties(tutorials.julia PROPERTIES FIXTURES_REQUIRED blasius_wheel
                     LABELS "docs;python;dropin" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 300)

set(_frameworks ${CMAKE_CURRENT_SOURCE_DIR}/check_frameworks.py)

if(TARGET blasius_jax_test_provider) # tests/addons/jax has its tests
    set(_jax ${PROJECT_SOURCE_DIR}/tests/addons/jax/jax_versions.txt)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_jax})
    file(STRINGS ${_jax} _versions REGEX "^[0-9]")
    foreach(_line IN LISTS _versions)
        string(REGEX MATCH "^[0-9.]+" _version "${_line}")
        foreach(_case IN ITEMS jax jax_served jax_library)
            string(REPLACE "jax" "tutorials.jax.${_version}" _name ${_case})
            add_test(NAME ${_name}
                     COMMAND ${_pytest} ${_frameworks}::test_${_case} --work ${_wheel_work}
                             --python=${CMAKE_BINARY_DIR}/tests/addons/jax/work/jax-${_version}/bin/python
                             --provider=$<TARGET_FILE:blasius_jax_test_provider>)
            set_tests_properties(${_name} PROPERTIES
                                 FIXTURES_REQUIRED "blasius_wheel;blasius_jax_wheel;blasius_jax_${_version}"
                                 LABELS "jax;slow" TIMEOUT 300)
        endforeach()
    endforeach()
endif()

foreach(_python IN LISTS BLASIUS_TEST_TORCH)
    execute_process(COMMAND ${_python} -I -c
                            "import importlib.metadata as m; print(m.version('torch').partition('+')[0], end='')"
                    OUTPUT_VARIABLE _version COMMAND_ERROR_IS_FATAL ANY)
    if(_version VERSION_LESS 2.6) # no AOTInductor packages in their present form
        continue()
    endif()
    foreach(_case IN ITEMS torch torch_alone torch_library)
        string(REPLACE "torch" "tutorials.torch.${_version}" _name ${_case})
        add_test(NAME ${_name} COMMAND ${_pytest} ${_frameworks}::test_${_case} --work ${_wheel_work}
                                      --python=${_python})
        set_tests_properties(${_name} PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_torch" LABELS "torch;slow"
                             PROCESSORS 2 TIMEOUT 900)
    endforeach()
endforeach()

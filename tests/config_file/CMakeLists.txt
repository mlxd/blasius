# SPDX-License-Identifier: Apache-2.0
#
# config_file.locations: which blasius.toml a program gets, by default, with -DBLASIUS_CONFIG_DIR
# (a second build, with no baseline) and with a choice at run time, and that nothing else is looked
# for (check_config_file.py).
add_executable(config_file_program program.c)
target_link_libraries(config_file_program PRIVATE BLASius::blasius)
target_link_options(config_file_program PRIVATE LINKER:--enable-new-dtags) # LD_LIBRARY_PATH picks the libblasius
add_library(config_file_record_opens SHARED record_opens.cpp)
target_compile_options(config_file_record_opens PRIVATE -Wall -Wextra -U_FORTIFY_SOURCE)
target_link_libraries(config_file_record_opens PRIVATE ${CMAKE_DL_LIBS})

blasius_add_pytest(config_file.locations ${CMAKE_CURRENT_SOURCE_DIR}/check_config_file.py
    --program $<TARGET_FILE:config_file_program> --recorder $<TARGET_FILE:config_file_record_opens>
    --src ${PROJECT_SOURCE_DIR} --build ${PROJECT_BINARY_DIR} --work ${CMAKE_CURRENT_BINARY_DIR}/work
    --libdir ${CMAKE_INSTALL_LIBDIR} --cc ${CMAKE_C_COMPILER} --cxx ${CMAKE_CXX_COMPILER})
set_tests_properties(config_file.locations PROPERTIES LABELS config TIMEOUT 1200)

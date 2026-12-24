# SPDX-License-Identifier: Apache-2.0
#
# blasius_bench_install_hook(PROGRAM <path> [COMPONENT <component>] [ARGS <arg>...])
#
# Run `blasius bench --write` during `cmake --install` (-DBLASIUS_BENCH_ON_INSTALL=ON;
# ADR 0007), so a source install ends with an `auto`
# configuration ranked on the machine it was installed on. <path> is the
# installed `blasius` command, relative to the install prefix (or absolute); ARGS
# are passed after --write (e.g. a shorter --budget). The hook is registered
# last, after every other install rule, so the bench runs against the
# installed libblasius and writes <prefix>/etc/blasius/blasius.toml,
# or the file in BLASIUS_CONFIG_DIR.
#
# It is skipped, with a Warning at install time, when:
#   - the build is cross-compiled (CMAKE_CROSSCOMPILING): the installed
#     command can't run on this machine, and this machine is not the one
#     to rank anyway;
#   - DESTDIR is set: the files are being staged for a package, not installed
#     where they will run, and the ranking belongs to the machine that installs
#     the package.
# A bench that runs and fails also warns; the install itself still succeeds,
# and `blasius bench --write` can be run by hand later.

include_guard(GLOBAL)

function(blasius_bench_install_hook)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "PROGRAM;COMPONENT" "ARGS")
    if(NOT arg_PROGRAM)
        message(FATAL_ERROR "blasius_bench_install_hook: PROGRAM is required")
    endif()
    set(component)
    if(arg_COMPONENT)
        set(component COMPONENT ${arg_COMPONENT})
    endif()

    if(CMAKE_CROSSCOMPILING)
        install(CODE "message(WARNING \"blasius bench: BLASIUS_BENCH_ON_INSTALL skipped: this build is cross-compiled \
(${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}), so the blasius command can't run here. Run `blasius bench --write` on the \
machine it is installed on.\")" ${component})
        return()
    endif()

    if(IS_ABSOLUTE "${arg_PROGRAM}")
        set(program "${arg_PROGRAM}")
    else()
        set(program "\${CMAKE_INSTALL_PREFIX}/${arg_PROGRAM}")
    endif()
    set(quoted "")
    foreach(a IN LISTS arg_ARGS)
        string(REPLACE "\\" "\\\\" a "${a}")
        string(REPLACE "\"" "\\\"" a "${a}")
        string(APPEND quoted " \"${a}\"")
    endforeach()

    install(CODE "
if(NOT \"\$ENV{DESTDIR}\" STREQUAL \"\")
    message(WARNING \"blasius bench: BLASIUS_BENCH_ON_INSTALL skipped: DESTDIR is set (\$ENV{DESTDIR}), so this \
install is staged, not where it will run. Run `blasius bench --write` once the files are in place.\")
else()
    message(STATUS \"blasius bench: ranking this machine's providers (BLASIUS_BENCH_ON_INSTALL)\")
    execute_process(COMMAND \"${program}\" bench --write${quoted} RESULT_VARIABLE _blasius_bench_rc)
    if(NOT _blasius_bench_rc EQUAL 0)
        message(WARNING \"blasius bench: exited with '\${_blasius_bench_rc}'; the install is complete, but no `auto` \
configuration was written. Run `blasius bench --write` by hand.\")
    endif()
endif()
" ${component})
endfunction()

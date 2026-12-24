# SPDX-License-Identifier: Apache-2.0
#
# BLASius from source in a meson build: a thin wrapper over the CMake build
# (docs/CONSUMING.md, "Build from source in meson"). CMake does all the building;
# this file holds no sources, flags or build options of its own. A parent
# project reaches it through a wrap and the standard fallback:
#
#   blasius_dep = dependency('blasius', fallback: ['blasius', 'blasius_dep'])
#
# so an installed BLASius found through pkg-config wins, and this runs only
# when there is none.
#
#   meson setup      CMake configure into <builddir>/cmake. What it passes:
#                    CMAKE_BUILD_TYPE from buildtype, BLASIUS_SHARED from
#                    default_library (static: OFF), CMAKE_INSTALL_LIBDIR from
#                    libdir (where `meson install` puts the libraries), and the
#                    cmake_args option (meson.options) after those.
#   meson compile    `cmake --build --target install` into <builddir>/stage, on
#                    every build (CMake decides what is out of date).
#   meson install    `cmake --install --component BLASius_Runtime` into the
#                    meson prefix (DESTDIR honoured): libblasius, the override
#                    library, the Shipped baseline and the licences.
#
# The dependencies take their flags from the pkg-config files CMake writes
# (cmake/BLASiusPkgConfig.cmake), read at setup time with the prefix set to the
# stage: blasius_dep, blasius_compat_dep, blasius_compat64_dep, blasius_fortran_dep
# and blasius_fortran64_dep where the target has the Fortran names, and, for a
# shared libblasius, blasius_override_dep. One this build has not is a not-found
# dependency.
# Each carries the variable `libdir`, the stage's library directory, for a
# build_rpath. A Consumer that compiles before the stage exists waits for it.
project('blasius', meson_version: '>=1.1.0')

cmake = find_program('cmake', version: '>=3.24')
pkg_config = find_program('pkg-config', 'pkgconf')
# The generator: meson's own build tool when there is one on PATH, so the
# CMake build runs in parallel; otherwise CMake's default.
ninja = find_program('ninja', 'samu', required: false)

cmake_build = meson.current_build_dir() / 'cmake'
stage = meson.current_build_dir() / 'stage'
shared = get_option('default_library') != 'static'
build_types = {
    'debug': 'Debug',
    'debugoptimized': 'RelWithDebInfo',
    'release': 'Release',
    'minsize': 'MinSizeRel',
}

configure = [cmake, '-S', meson.current_source_dir(), '-B', cmake_build,
             '-DCMAKE_INSTALL_PREFIX=' + stage,
             '-DCMAKE_INSTALL_LIBDIR=' + get_option('libdir'),
             '-DBLASIUS_SHARED=' + (shared ? 'ON' : 'OFF')]
if ninja.found()
    configure += ['-G', 'Ninja', '-DCMAKE_MAKE_PROGRAM=' + ninja.full_path()]
endif
# plain and custom add no flags of their own; unset would mean Release.
configure += '-DCMAKE_BUILD_TYPE=' + build_types.get(get_option('buildtype'), 'None')
configured = run_command(configure + get_option('cmake_args'), check: false)
if configured.returncode() != 0
    error('BLASius CMake configure failed:\n' + configured.stdout() + configured.stderr())
endif

stage_target = custom_target('blasius-stage',
    output: 'stage',
    command: [cmake, '--build', cmake_build, '--target', 'install'],
    console: true,
    build_always_stale: true,
    build_by_default: true)

meson.add_install_script(cmake, '--install', cmake_build, '--component', 'BLASius_Runtime',
                         '--prefix', get_option('prefix'),
                         install_tag: 'runtime')

# pkg-config <args> on the files of the CMake build, prefix set to the stage.
pc_env = {'PKG_CONFIG_PATH': cmake_build / 'pkgconfig'}
pc = [pkg_config, '--define-variable=prefix=' + stage]
pc_link = shared ? [] : ['--static']
version = run_command(pc, '--modversion', 'blasius', env: pc_env, check: true).stdout().strip()

fs = import('fs')
foreach name : ['blasius', 'blasius-compat', 'blasius-compat64', 'blasius-fortran', 'blasius-fortran64',
                'blasius-override']
    if not fs.exists(cmake_build / 'pkgconfig' / name + '.pc')
        dep = dependency('', required: false)
    else
        cflags = run_command(pc, '--cflags', name, env: pc_env, check: true).stdout().strip().split()
        libs = run_command(pc, '--libs', pc_link, name, env: pc_env, check: true).stdout().strip().split()
        libdir = run_command(pc, '--variable=libdir', name, env: pc_env, check: true).stdout().strip()
        dep = declare_dependency(compile_args: cflags, link_args: libs, sources: stage_target,
                                 version: version, variables: {'libdir': libdir})
        meson.override_dependency(name, dep)
    endif
    set_variable(name.underscorify() + '_dep', dep)
endforeach

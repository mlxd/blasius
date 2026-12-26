# SPDX-License-Identifier: Apache-2.0
#
# A meson Consumer that builds BLASius from source when no installed copy is
# found (docs/CONSUMING.md, "Build from source in meson"): dependency() looks for
# blasius.pc first, and otherwise falls back to subprojects/blasius.wrap, the
# root meson.build of BLASius, which drives its CMake build. Driven by
# tests/consumers/meson/meson_check.cmake (MODE=subproject).
project('blasius_meson_subproject', 'c', meson_version: '>=1.1.0')

blasius_dep = dependency('blasius', version: '>=0.2', fallback: ['blasius', 'blasius_dep'])
blasius_compat_dep = dependency('blasius-compat', version: '>=0.2',
                                fallback: ['blasius', 'blasius_compat_dep'])

# build_rpath: the library directory of the installed copy or of the
# subproject's stage. Installed, the programs find libblasius in the prefix's
# libdir, where `meson install` puts BLASius's runtime files.
origin = host_machine.system() == 'darwin' ? '@loader_path' : '$ORIGIN'
libdir = blasius_dep.get_variable(pkgconfig: 'libdir', internal: 'libdir')
foreach program : ['prefixed', 'compat']
    executable(program, program + '.c',
               dependencies: program == 'compat' ? blasius_compat_dep : blasius_dep,
               build_rpath: libdir,
               install: true,
               install_rpath: origin / '..' / get_option('libdir'))
endforeach

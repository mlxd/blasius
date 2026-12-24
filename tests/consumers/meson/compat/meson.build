# SPDX-License-Identifier: Apache-2.0
#
# A meson Consumer whose source calls the standard CBLAS name and links
# blasius-compat, which settles that name at static link time and routes the
# call through dispatch (docs/CONSUMING.md, "Consume in meson"). Driven by
# tests/consumers/meson/meson_check.cmake.
project('blasius_meson_compat', 'c', meson_version: '>=1.1.0')

# Requires: blasius in blasius-compat.pc adds libblasius after the archive.
blasius_compat_dep = dependency('blasius-compat', version: '>=0.1')

executable('compat', 'main.c',
           dependencies: blasius_compat_dep,
           build_rpath: blasius_compat_dep.get_variable(pkgconfig: 'libdir'))

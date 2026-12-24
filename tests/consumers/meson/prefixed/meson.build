# SPDX-License-Identifier: Apache-2.0
#
# A meson Consumer of an installed BLASius through pkg-config (docs/CONSUMING.md,
# "Consume in meson"). PKG_CONFIG_PATH names <prefix>/lib/pkgconfig; for a
# static libblasius, configure with -Dprefer_static=true. Driven by
# tests/consumers/meson/meson_check.cmake.
project('blasius_meson_prefixed', 'c', meson_version: '>=1.1.0')

blasius_dep = dependency('blasius', version: '>=0.1')

# The rpath reaches libblasius, and through it the Shipped baseline beside it.
executable('prefixed', 'main.c',
           dependencies: blasius_dep,
           build_rpath: blasius_dep.get_variable(pkgconfig: 'libdir'))

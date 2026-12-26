# SPDX-License-Identifier: Apache-2.0
#
# The meson-python Consumer's extension: C, the Python stable ABI, and libblasius
# linked dynamically from the `blasius` wheel, found through its pkg-config file.
project('blasius_meson_consumer', 'c', version: '0.0.0', meson_version: '>=1.2.3')

py = import('python').find_installation(pure: false)

# blasius.pc from the blasius wheel: PKG_CONFIG_PATH is blasius.get_pkgconfig_dir()
# (build-wheel.sh). The version range is the pin in pyproject.toml.
blasius = dependency('blasius', method: 'pkg-config', version: ['>=0.2.0', '<0.3'])
message('BLASIUS_PKGCONFIG_LIBDIR=[' + blasius.get_variable(pkgconfig: 'libdir') + ']')

py.extension_module(
    '_core',
    'src/_core.c',
    dependencies: [blasius, dependency('dl')],
    limited_api: '3.12',
    install: true,
    subdir: 'blasius_meson_consumer',
    # Installed at site-packages/blasius_meson_consumer/; libblasius is in
    # site-packages/blasius/lib.
    install_rpath: '$ORIGIN/../blasius/lib',
)
py.install_sources('src/blasius_meson_consumer/__init__.py', subdir: 'blasius_meson_consumer')

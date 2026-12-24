// SPDX-License-Identifier: Apache-2.0
/**
 * @file runner.cpp
 * @brief CMake-route driver of the `loaded` stand-in's loader.
 *
 * argv[1]: the path to dlopen, or `--soname` for the bare SONAME through the
 * loader's RUNPATH. argv[2], optional: the comparison provider (see
 * loader.cpp).
 */
#include <string_view>

extern "C" int loaded_run(const char* path, const char* compare);

int main(int argc, char** argv) {
    const char* path = argc > 1 && std::string_view(argv[1]) != "--soname" ? argv[1] : nullptr;
    return loaded_run(path, argc > 2 ? argv[2] : nullptr) == 0 ? 0 : 1;
}

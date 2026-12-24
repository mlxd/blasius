// SPDX-License-Identifier: Apache-2.0
/**
 * @file runner.cpp
 * @brief CMake-route driver of the `linked` stand-in: runs the program library's checks.
 *
 * argv[1], optional: the comparison provider (see program.cpp).
 */

/** @brief The program library's entry: run its checks, comparing against @p compare; 0 on success. */
extern "C" int linked_run(const char* compare);

int main(int argc, char** argv) { return linked_run(argc > 1 ? argv[1] : nullptr) == 0 ? 0 : 1; }

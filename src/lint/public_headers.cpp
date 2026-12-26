// SPDX-License-Identifier: Apache-2.0
/**
 * @file public_headers.cpp
 * @brief Brings the public C++ headers under `lint.clang-tidy` as a Consumer
 *        includes them.
 *
 * No library source includes the header-only wrapper blasius.hpp, so before
 * this unit `lint.clang-tidy` never analysed the most visible C++ in the
 * project. The C++-only headers under `abi/` are listed here too; the C
 * headers that are also valid C (blasius_int.h) go in both units. See public_headers.c for the C headers and how the gate checks
 * that every public header is included by one of the two.
 */
#include <blasius/blasius.hpp>
#include <blasius/blasius_expected.hpp>
#include <blasius/blasius_int.h>
// The C++ definitions the public C headers are generated from. The C
// headers include them under C++, but each is listed so the coverage guard
// sees it.
#include <blasius/abi/c_enumerator.hpp>
#include <blasius/abi/config.hpp>
#include <blasius/abi/gpu.hpp>
#include <blasius/abi/lapack_info.hpp>
#include <blasius/abi/provider_spec.hpp>
#include <blasius/abi/runtime.hpp>
#include <blasius/abi/sparse.hpp>
#include <blasius/abi/status.hpp>
#include <blasius/abi/types.hpp>
#include <blasius/abi/width.hpp>

// A C++ Consumer may register a statically linked provider too.
#ifndef __APPLE__
#define BLASIUS_PROVIDER_NAME   "lintblas"
#define BLASIUS_PROVIDER_WIDTH  BLASIUS_WIDTH_ILP64
#define BLASIUS_PROVIDER_PREFIX lint_
#define BLASIUS_PROVIDER_SUFFIX 64_
#include <blasius/register_provider.h>
#endif

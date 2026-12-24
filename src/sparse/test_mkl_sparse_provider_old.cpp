// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_mkl_sparse_provider_old.cpp
 * @brief Makes the stand-in MKL say that it is oneMKL 2024.0, whose sparse results the Adapter does not trust.
 */

namespace {

/** @brief MKLVersion, as mkl_types.h declares it. */
struct FakeMklVersion {
    int major;
    int minor;
    int update;
    const char* status;
    const char* build;
    const char* processor;
    const char* platform;
};

} // namespace

extern "C" void MKL_Get_Version(FakeMklVersion* version);
extern "C" void MKL_Get_Version(FakeMklVersion* version) {
    *version = {.major = 2024, .minor = 0, .update = 0, .status = "", .build = "", .processor = "", .platform = ""};
}

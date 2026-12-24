// SPDX-License-Identifier: Apache-2.0
/**
 * @file device_types.hpp
 * @brief Tag types for the Backends (the hardware a provider runs on): CPU
 *        kinds and GPU kinds.
 *
 * Reserved for GPU work, which is design-gated: CPU is the only Backend
 * BLASius serves today (blasius_backend in blasius_provider_spec.h).
 */
#ifndef BLASIUS_CONFIG_DEVICE_TYPES_HPP
#define BLASIUS_CONFIG_DEVICE_TYPES_HPP

namespace blasius {

/** @brief Backend tag types, with a shallow hierarchy (each kind derives from CPU or GPU). */
namespace devices {

/**
 * @brief Generic CPU type.
 *
 */
struct CPU {};

/**
 * @brief x86_64 / amd64 CPU type.
 *
 */
struct X64_CPU : CPU {};

/**
 * @brief aarch64 CPU type.
 *
 */
struct ARM64_CPU : CPU {};

/**
 * @brief Generic GPU type
 *
 */
struct GPU {};

/**
 * @brief NVIDIA CUDA GPU type.
 *
 */
struct CUDA_GPU : GPU {};

/**
 * @brief AMD ROCM GPU type.
 *
 */
struct ROCM_GPU : GPU {};

} // namespace devices

} // namespace blasius

#endif // BLASIUS_CONFIG_DEVICE_TYPES_HPP

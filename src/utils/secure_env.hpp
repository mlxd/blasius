// SPDX-License-Identifier: Apache-2.0
/**
 * @file secure_env.hpp
 * @brief blasius::config::secure_env: the library's one environment reader.
 */
#ifndef BLASIUS_UTILS_SECURE_ENV_HPP
#define BLASIUS_UTILS_SECURE_ENV_HPP

#include <cstdlib>
#ifdef __APPLE__
#include <unistd.h>
#endif

namespace blasius::config {

/**
 * @brief The environment reader the library uses by default: secure_getenv (macOS: nothing when
 *        issetugid()), so a setuid or setgid process ignores BLASius env.
 *
 * getenv is mt-unsafe only against a concurrent setenv/putenv. BLASius writes the environment
 * nowhere but the load-time instance marker (instance_guard.cpp), and a consumer that writes it
 * while BLASius reads configuration races in libc whatever BLASius does. secure_getenv is outside
 * concurrency-mt-unsafe's list; macOS and Windows have only getenv, exempted for the same reason.
 *
 * @param name The variable.
 * @return Its value, or null when it is not set or not to be trusted.
 */
[[nodiscard]] inline const char* secure_env(const char* name) noexcept {
#ifdef __APPLE__
    if (issetugid() != 0) { return nullptr; }
#endif
#if defined(__APPLE__) || defined(_WIN32)
    return std::getenv(name); // BLASIUS_ALLOW_GETENV NOLINT(concurrency-mt-unsafe): the platform has no other reader; see above
#else
    return ::secure_getenv(name); // BLASIUS_ALLOW_GETENV: the reader itself
#endif
}

} // namespace blasius::config

#endif // BLASIUS_UTILS_SECURE_ENV_HPP

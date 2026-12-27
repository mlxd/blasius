// SPDX-License-Identifier: Apache-2.0
/**
 * @file process_env.hpp
 * @brief The one place that writes the process environment: the load-time instance marker
 *        (instance_guard.cpp) and the tests. secure_env.hpp reads it.
 */
#ifndef BLASIUS_UTILS_PROCESS_ENV_HPP
#define BLASIUS_UTILS_PROCESS_ENV_HPP

#include <cstdlib>
#include <string>

namespace blasius::config {

/**
 * @brief Set an environment variable. No other thread may read or write the environment meanwhile.
 * @return Whether it was set.
 */
inline bool setEnv(const std::string& name, const std::string& value) {
#ifdef _WIN32
    return _putenv_s(name.c_str(), value.c_str()) == 0;
#else
    return ::setenv(name.c_str(), value.c_str(), 1) == 0; // NOLINT(concurrency-mt-unsafe): POSIX has no thread-safe way to do this
#endif
}

/** @brief Remove an environment variable, under the same condition as setEnv(). */
inline void unsetEnv(const std::string& name) {
#ifdef _WIN32
    _putenv_s(name.c_str(), "");
#else
    ::unsetenv(name.c_str()); // NOLINT(concurrency-mt-unsafe): POSIX has no thread-safe way to do this
#endif
}

} // namespace blasius::config

#endif // BLASIUS_UTILS_PROCESS_ENV_HPP

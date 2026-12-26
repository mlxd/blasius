// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_helpers.hpp
 * @brief What the tests of several directories share. Test code only.
 */
#ifndef BLASIUS_UTILS_TEST_HELPERS_HPP
#define BLASIUS_UTILS_TEST_HELPERS_HPP

#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "process_env.hpp"
#include "secure_env.hpp"

namespace blasius::test {

using config::secure_env;
using config::setEnv;
using config::unsetEnv;

/**
 * @brief The value of an optional that a test needs; an empty one ends the case with an exception.
 * @param value The optional.
 * @return Its value: a copy, so a temporary optional is fine.
 */
template <class T>
[[nodiscard]] T required(const std::optional<T>& value) {
    if (!value) { throw std::logic_error("the test needs a value, and this optional is empty"); }
    return *value;
}

/** @brief An environment variable set for one scope, then put back as it was. */
class ScopedEnv {
  public:
    /** @brief Set @p name to @p value until the end of the scope. */
    ScopedEnv(std::string name, const std::string& value) : name_(std::move(name)) {
        if (const char* before = secure_env(name_.c_str()); before != nullptr) { before_ = before; }
        if (!setEnv(name_, value)) { throw std::runtime_error("cannot set " + name_); }
    }
    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv(ScopedEnv&&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;
    ScopedEnv& operator=(ScopedEnv&&) = delete;
    ~ScopedEnv() {
        if (before_) {
            setEnv(name_, *before_);
        } else {
            unsetEnv(name_);
        }
    }

  private:
    std::string name_;
    std::optional<std::string> before_;
};

} // namespace blasius::test

#endif // BLASIUS_UTILS_TEST_HELPERS_HPP

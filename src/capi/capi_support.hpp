// SPDX-License-Identifier: Apache-2.0
/**
 * @file capi_support.hpp
 * @brief Helpers shared by the C layer (the hourglass of ADR 0005): status
 *        mapping and the no-exception guard.
 *
 * Caller attribution uses BLASIUS_RETURN_ADDRESS() from compiler.hpp.
 */
#ifndef BLASIUS_CAPI_CAPI_SUPPORT_HPP
#define BLASIUS_CAPI_CAPI_SUPPORT_HPP

#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <string_view>

#include "blasius/blasius_status.h"
#include "errors.hpp"
#include "provider_spec.hpp"
#include "resolver.hpp"

namespace blasius::capi {

/** @brief The resolver's and spec layer's status: the values match. */
[[nodiscard]] constexpr blasius_status toC(status s) noexcept { return static_cast<blasius_status>(s); }

/** @brief An expected-style result at the C boundary: ok, or its error's status. */
template <class T>
[[nodiscard]] constexpr blasius_status toC(const expected<T, status>& r) noexcept {
    return r ? BLASIUS_STATUS_OK : toC(r.error());
}

/**
 * @brief A dispatch-core status (Swap, prepare).
 *
 * InvalidConfig, which a Swap reports when no library can be named for the spec (an unknown word,
 * or a word with no library on this platform), is a library that was not found.
 */
[[nodiscard]] constexpr blasius_status toC(Status s) noexcept {
    switch (s) {
        case Status::Ok: return BLASIUS_STATUS_OK;
        case Status::LibraryNotFound: return BLASIUS_STATUS_LIBRARY_NOT_FOUND;
        case Status::SymbolNotFound: return BLASIUS_STATUS_SYMBOL_NOT_FOUND;
        case Status::NoProvider: return BLASIUS_STATUS_NO_PROVIDER;
        case Status::InvalidConfig: return BLASIUS_STATUS_LIBRARY_NOT_FOUND;
        case Status::Unsupported: return BLASIUS_STATUS_UNSUPPORTED;
        case Status::ProviderFailure: return BLASIUS_STATUS_PROVIDER_FAILURE;
        case Status::SwappedWithBypass: return BLASIUS_STATUS_SWAPPED_WITH_BYPASS;
        case Status::RefusedSameNamesBothWidths: return BLASIUS_STATUS_REFUSED_SAME_NAMES_BOTH_WIDTHS;
        case Status::RefusedOpenMpFamily: return BLASIUS_STATUS_REFUSED_OPENMP_FAMILY;
        case Status::IsolationFailed: return BLASIUS_STATUS_ISOLATION_FAILED;
        case Status::Unserved: return BLASIUS_STATUS_UNSERVED;
    }
    return BLASIUS_STATUS_INTERNAL_ERROR;
}

/**
 * @brief Run `f` (returning blasius_status) so that no exception leaves: anything thrown becomes
 *        BLASIUS_STATUS_INTERNAL_ERROR.
 */
template <class F>
[[nodiscard]] blasius_status guarded(F&& f) noexcept {
    try {
        return f();
    } catch (...) { return BLASIUS_STATUS_INTERNAL_ERROR; }
}

/**
 * @brief Copies strings into a caller's buffer (ADR 0005's buffer rule), one after another from
 *        `at`; the caller has checked that they fit, using bytes().
 */
class StringWriter {
  public:
    /** @brief Write strings starting at `at`. */
    explicit StringWriter(char* at) : at_(at) {}
    /** @brief NULL for an absent (empty) string unless `always`. */
    const char* put(std::string_view s, bool always = false) {
        if (s.empty() && !always) { return nullptr; }
        std::memcpy(at_, s.data(), s.size());
        at_[s.size()] = '\0';
        const char* r = at_;
        at_ += s.size() + 1;
        return r;
    }
    /** @brief What put(s, always) takes. */
    static std::size_t bytes(std::string_view s, bool always = false) { return s.empty() && !always ? 0 : s.size() + 1; }

  private:
    char* at_;
};

/**
 * @brief Bytes `n` objects of T take at the head of a caller's buffer, counting the worst-case
 *        padding so the size needed does not depend on its address.
 */
template <class T>
[[nodiscard]] constexpr std::size_t arrayBytes(std::size_t n) noexcept {
    return (alignof(T) - 1) + (n * sizeof(T));
}

/**
 * @brief Where `n` objects of T go in `buf[0..cap)`, aligned; null when they do not fit (never,
 *        when cap >= arrayBytes<T>(n)).
 *
 * The strings follow at `end`.
 */
template <class T>
[[nodiscard]] T* placeArray(void* buf, std::size_t cap, std::size_t n, char*& end) noexcept {
    void* at = buf;
    std::size_t space = cap;
    if (std::align(alignof(T), n * sizeof(T), at, space) == nullptr) { return nullptr; }
    auto* first = static_cast<T*>(at);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): byte address of the end of an array in a raw buffer
    end = reinterpret_cast<char*>(first + n);
    return first;
}

/**
 * @brief The caller of a configuration request: the attribution the Python module set for this
 *        thread with blasius_private_attribute_next (consumed here), or else dladdr on
 *        `return_address`.
 */
[[nodiscard]] config::caller_info requestCaller(const void* return_address);

} // namespace blasius::capi

#endif // BLASIUS_CAPI_CAPI_SUPPORT_HPP

// SPDX-License-Identifier: Apache-2.0
/**
 * @file func_dispatcher.hpp
 * @brief Call a function through one generic entry point, with or without a
 *        per-object lock.
 *
 * A small utility from the first BLASius prototype: FuncDispatcherTS
 * serialises every call through a mutex, FuncDispatcher forwards without
 * one. Nothing in the library uses them today: the dispatch path calls
 * through the symbol table directly (stub_dispatch.hpp).
 */
#ifndef BLASIUS_MGR_FUNC_DISPATCHER_HPP
#define BLASIUS_MGR_FUNC_DISPATCHER_HPP
#include <functional>
#include <iostream>
#include <mutex>
#include <type_traits>

/**
 * @brief Calls any callable with its arguments under a per-object mutex, so
 *        calls through one object never overlap.
 */
class FuncDispatcherTS final {
  public:
    explicit FuncDispatcherTS() = default;
    ~FuncDispatcherTS() = default;

    FuncDispatcherTS(const FuncDispatcherTS&) = delete;
    FuncDispatcherTS(FuncDispatcherTS&&) = delete;
    FuncDispatcherTS& operator=(const FuncDispatcherTS&) = delete;
    FuncDispatcherTS& operator=(FuncDispatcherTS&&) = delete;

    /**
     * @brief Call `func(args...)` with the lock held.
     * @param func The callable.
     * @param args Its arguments, forwarded.
     * @return What `func` returns.
     */
    template <class Func, class... Args>
    auto fn(Func&& func, Args&&... args) noexcept -> decltype(auto) {
        std::lock_guard lk(mtx);
        if constexpr (std::is_void_v<std::invoke_result_t<Func, Args...>>) {
            std::invoke(std::forward<Func>(func), std::forward<Args>(args)...);
        } else {
            return std::invoke(std::forward<Func>(func), std::forward<Args>(args)...);
        }
    }

  private:
    mutable std::mutex mtx; /**< Serialises every fn() call on this object. */
};

/**
 * @brief Calls any callable with its arguments, with no lock; use
 *        FuncDispatcherTS where calls may overlap.
 */
class FuncDispatcher final {
  public:
    explicit FuncDispatcher() = default;
    ~FuncDispatcher() = default;

    FuncDispatcher(const FuncDispatcher&) = delete;
    FuncDispatcher(FuncDispatcher&&) = delete;
    FuncDispatcher& operator=(const FuncDispatcher&) = delete;
    FuncDispatcher& operator=(FuncDispatcher&&) = delete;

    /**
     * @brief Call `func(args...)`.
     * @param func The callable.
     * @param args Its arguments, forwarded.
     * @return What `func` returns.
     */
    template <class Func, class... Args>
    static constexpr auto fn(Func&& func, Args&&... args) noexcept -> decltype(auto) {
        if constexpr (std::is_void_v<std::invoke_result_t<Func, Args...>>) {
            std::invoke(std::forward<Func>(func), std::forward<Args>(args)...);
        } else {
            return std::invoke(std::forward<Func>(func), std::forward<Args>(args)...);
        }
    }

  private:
};

#endif // BLASIUS_MGR_FUNC_DISPATCHER_HPP

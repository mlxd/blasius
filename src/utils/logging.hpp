// SPDX-License-Identifier: Apache-2.0
/**
 * @file logging.hpp
 * @brief The logger: level-gated, structured records, and the process-wide
 *        log sink.
 *
 * Levels: "off" | "error" | "warning" (default) | "info" | "debug".
 * Until the configuration resolves, the level is BLASIUS_LOG as read by
 * the resolver's environment reader (config::secure_env), so messages
 * from the resolution itself are gated too. When the process-wide
 * fields resolve, the resolved `log` field (any source) sets it
 * (setLogLevel).
 *
 * Every record carries a blasius_log_event and, where they apply, the
 * Slot, routine, provider and Baseline provider (LogFields). The gate
 * runs first; a record that passes goes to the sink: the Application
 * override, else the Consumer default, else stderr.
 *
 * The contract with the sink, kept here rather than at each call site:
 *   - No BLASius lock is held while a sink runs. Every internal lock is
 *     a LogDeferringMutex: while a thread holds one, its records queue
 *     on that thread and go out when it holds none. (The resolver's
 *     own mutex queues its messages itself and sends them after
 *     unlocking.)
 *   - The (fn, user) pair is read whole under the sink mutex, which is
 *     never held while a sink runs. A set waits until every delivery
 *     that read an older pair has returned, so after it returns the
 *     replaced sink sees nothing. A set made from inside a sink cannot
 *     wait for itself and does not wait at all.
 *   - An exception escaping a sink is caught and dropped.
 *
 * Header-only, as before, so the resolver library and its tests use it
 * without libblasius; inside libblasius the state is one per process.
 */
#ifndef BLASIUS_UTILS_LOGGING_HPP
#define BLASIUS_UTILS_LOGGING_HPP
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "blasius/blasius_config.h"
#include "compiler.hpp"

namespace blasius {

namespace config {
// resolver.hpp: the one environment reader of the library.
// NOLINTNEXTLINE(readability-redundant-declaration): declared here too so logging need not include the resolver
[[nodiscard]] const char* secure_env(const char* name) noexcept;
} // namespace config

/**
 * @brief How much the logger lets through; each level includes those before it.
 *
 * Off lets nothing through; Warning is the default. The values match ::blasius_log_level.
 */
enum class LogLevel : std::uint8_t { Off = 0, Error = 1, Warning = 2, Info = 3, Debug = 4 };

/** @brief The level a `log` value names; nullopt for anything else. */
inline std::optional<LogLevel> parseLogLevel(std::string_view s) {
    if (s == "off") { return LogLevel::Off; }
    if (s == "error") { return LogLevel::Error; }
    if (s == "warning") { return LogLevel::Warning; }
    if (s == "info") { return LogLevel::Info; }
    if (s == "debug") { return LogLevel::Debug; }
    return std::nullopt;
}

namespace detail {
/** @brief g_log_level before anything set it: logLevel() then reads BLASIUS_LOG. */
inline constexpr int kLogLevelUnset = -1;
/** @brief The process-wide level, as an int so that "unset" fits. */
inline std::atomic<int> g_log_level{kLogLevelUnset};
} // namespace detail

/** @brief Process-wide log level: the resolved `log` field once set, else BLASIUS_LOG. */
inline LogLevel logLevel() {
    int v = detail::g_log_level.load(std::memory_order_relaxed);
    if (v != detail::kLogLevelUnset) { return static_cast<LogLevel>(v); }
    const char* env = config::secure_env("BLASIUS_LOG");
    const auto parsed = env != nullptr ? parseLogLevel(env) : std::nullopt;
    v = static_cast<int>(parsed.value_or(LogLevel::Warning));
    int expected = detail::kLogLevelUnset;
    detail::g_log_level.compare_exchange_strong(expected, v, std::memory_order_relaxed);
    return static_cast<LogLevel>(detail::g_log_level.load(std::memory_order_relaxed));
}

/** @brief Set the level from now on (the resolved `log` field). */
inline void setLogLevel(LogLevel level) { detail::g_log_level.store(static_cast<int>(level), std::memory_order_relaxed); }

/**
 * @brief The structured part of a record.
 *
 * Strings are copied before the call that takes them returns; empty means absent (NULL in the
 * record).
 */
struct LogFields {
    blasius_log_event event = BLASIUS_LOG_EVENT_OTHER; /**< what happened, for a sink that filters */
    blasius_slot slot = BLASIUS_SLOT_NONE;             /**< the Slot it happened on */
    std::string_view routine;                          /**< the routine called */
    std::string_view provider;                         /**< the provider involved */
    std::string_view baseline;                         /**< the Baseline provider that served instead */
};

/** @brief The dense Slot of an index width (`ilp64` true for ILP64). */
constexpr blasius_slot denseSlot(bool ilp64) { return ilp64 ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64; }
/** @brief The sparse Slot of an index width (`ilp64` true for ILP64). */
constexpr blasius_slot sparseSlot(bool ilp64) { return ilp64 ? BLASIUS_SPARSE_ILP64 : BLASIUS_SPARSE_LP64; }

/**
 * @brief The two programmatic tiers of the sink (ADR 0004).
 *
 * Application, set by the Application, wins over ConsumerDefault, set by a Consumer library.
 */
enum class SinkTier : std::uint8_t { Application, ConsumerDefault };

/** @brief Which tier holds the effective sink, and who set each, for blasius_explain. */
struct SinkReport {
    bool application = false;                         /**< an Application override is set */
    bool consumer_default = false;                    /**< a Consumer default is set */
    std::string application_object, application_file; /**< the object and source file that set the override */
    std::string consumer_object, consumer_file;       /**< the object and source file that set the default */
};

namespace detail {

/** @brief The level's name as the stderr default prints it ("warning"); empty for Off. */
constexpr const char* levelTag(LogLevel l) {
    switch (l) {
        case LogLevel::Error: return "error";
        case LogLevel::Warning: return "warning";
        case LogLevel::Info: return "info";
        case LogLevel::Debug: return "debug";
        default: return "";
    }
}

/** @brief A record with its own strings, for a record that waits. */
struct OwnedRecord {
    LogLevel level = LogLevel::Info;
    blasius_log_event event = BLASIUS_LOG_EVENT_OTHER;
    blasius_slot slot = BLASIUS_SLOT_NONE;
    std::string routine, provider, baseline, message;
    bool has_routine = false, has_provider = false, has_baseline = false;

    /** @brief Copy @p f's strings and take @p text. */
    OwnedRecord(LogLevel l, const LogFields& f, std::string text) :
        level(l),
        event(f.event),
        slot(f.slot),
        routine(f.routine),
        provider(f.provider),
        baseline(f.baseline),
        message(std::move(text)),
        has_routine(!f.routine.empty()),
        has_provider(!f.provider.empty()),
        has_baseline(!f.baseline.empty()) {}

    /** @brief The C record a sink receives; its pointers are valid while this object lives. */
    [[nodiscard]] blasius_log_record view() const noexcept {
        return blasius_log_record{
            .level = static_cast<blasius_log_level>(level),
            .event = event,
            .slot = slot,
            .routine = has_routine ? routine.c_str() : nullptr,
            .provider = has_provider ? provider.c_str() : nullptr,
            .baseline = has_baseline ? baseline.c_str() : nullptr,
            .message = message.c_str(),
        };
    }
};

/**
 * @brief The stderr default: the message as it always printed (std::cerr, so a redirected rdbuf
 *        still captures it), one write per record.
 */
inline void printToStderr(const blasius_log_record& rec) {
    std::string line = "blasius[";
    line += levelTag(static_cast<LogLevel>(rec.level));
    line += "]: ";
    line += rec.message != nullptr ? rec.message : "";
    line += '\n';
    std::cerr.write(line.data(), static_cast<std::streamsize>(line.size()));
}

/**
 * @brief One delivery in flight: on the delivering thread's stack, linked into the sink state while
 *        the sink runs, so a set can wait for it.
 */
struct SinkCall {
    blasius_log_fn fn = nullptr; /**< the sink this delivery read; null for stderr */
    void* user = nullptr;        /**< its user pointer */
    std::uint64_t gen = 0;       /**< SinkState::gen when it was read */
    std::thread::id thread;      /**< the delivering thread */
    SinkCall* prev = nullptr;    /**< list links, guarded by SinkState::mu */
    SinkCall* next = nullptr;    /**< list links, guarded by SinkState::mu */
};

/** @brief One tier of the sink: the callback, its user pointer, and who set it. */
struct SinkSlot {
    blasius_log_fn fn = nullptr; /**< null: tier not set */
    void* user = nullptr;        /**< passed back to @p fn */
    std::string object, file;    /**< the object and source file that set it, for blasius_explain */
};

/** @brief The process-wide sink: both tiers and the deliveries in flight, under one mutex. */
struct SinkState {
    std::mutex mu; // never held while a sink runs
    std::condition_variable done;
    SinkSlot app, consumer;
    std::uint64_t gen = 0; /**< bumped by every set */
    SinkCall* calls = nullptr;
    int waiters = 0;

    /** @brief The tier that receives records: the Application override when set, else the Consumer default. */
    [[nodiscard]] const SinkSlot& effective() const noexcept { return app.fn != nullptr ? app : consumer; }
    /** @brief Whether thread @p me is inside a sink right now (a set from a sink must not wait for itself). */
    [[nodiscard]] bool threadInCall(std::thread::id me) const noexcept {
        for (const SinkCall* c = calls; c != nullptr; c = c->next) {
            if (c->thread == me) { return true; }
        }
        return false;
    }
    /** @brief Whether a delivery that read a pair older than generation @p g is still running. */
    [[nodiscard]] bool olderCallRunning(std::uint64_t g) const noexcept {
        for (const SinkCall* c = calls; c != nullptr; c = c->next) {
            if (c->gen < g) { return true; }
        }
        return false;
    }
};

/** @brief The process's sink state, built on first use and never destroyed. */
inline SinkState& sinkState() {
    // Never destroyed: a thread may still log while the process exits.
    static auto* const s = new SinkState;
    return *s;
}

/**
 * @brief Call a Consumer's or Application's log sink with one record.
 *
 * A C sink's record parameter is `const struct blasius_log_record*`. Under C++ that name is the
 * C++ definition, `blasius::abi::log_record`: the same layout and calling
 * convention under a different type name. Clang's function-type check (UBSan `function`)
 * compares type names, so it would report every call to a C sink; it is switched off for this
 * one call, as for the composite's calls in lapacke_composite.cpp.
 *
 * @param fn The sink.
 * @param user The sink's user pointer.
 * @param rec The record.
 */
BLASIUS_NO_SANITIZE_FUNCTION inline void callSink(blasius_log_fn fn, void* user, const blasius_log_record* rec) { fn(user, rec); }

/**
 * @brief Send one record to the effective sink now.
 *
 * No BLASius lock may be held.
 */
inline void deliver(const blasius_log_record& rec) {
    auto& s = sinkState();
    SinkCall call;
    call.thread = std::this_thread::get_id();
    {
        const std::scoped_lock lk(s.mu);
        const auto& e = s.effective();
        call.fn = e.fn;
        call.user = e.user;
        call.gen = s.gen;
        call.next = s.calls;
        if (s.calls != nullptr) { s.calls->prev = &call; }
        s.calls = &call;
    }
    try {
        if (call.fn != nullptr) {
            callSink(call.fn, call.user, &rec);
        } else {
            printToStderr(rec);
        }
    } catch (...) { // NOLINT(bugprone-empty-catch): a sink must not throw; if it does, the record is dropped
    }
    const std::scoped_lock lk(s.mu);
    if (call.prev != nullptr) {
        call.prev->next = call.next;
    } else {
        s.calls = call.next;
    }
    if (call.next != nullptr) { call.next->prev = call.prev; }
    if (s.waiters > 0) { s.done.notify_all(); }
}

/** @brief Records a thread produced while it held a LogDeferringMutex. */
struct Deferred {
    int depth = 0;
    std::vector<OwnedRecord> pending;
};

/** @brief This thread's held-back records. */
inline Deferred& deferred() {
    thread_local Deferred d;
    return d;
}

/** @brief Deliver this thread's held-back records, including any a sink adds while they go out. */
inline void flushDeferred() {
    auto& d = deferred();
    // A sink may log again through a BLASius call, and that call may flush in
    // turn: each pass takes the queue as it stands.
    while (!d.pending.empty()) {
        std::vector<OwnedRecord> batch;
        batch.swap(d.pending);
        for (const auto& r : batch) {
            deliver(r.view());
        }
    }
}

/** @brief Deliver one record now, or hold it back while this thread holds a LogDeferringMutex. */
inline void emit(LogLevel level, const LogFields& f, std::string text) {
    auto& d = deferred();
    if (d.depth > 0) {
        d.pending.emplace_back(level, f, std::move(text));
        return;
    }
    const OwnedRecord r{level, f, std::move(text)};
    deliver(r.view());
}

} // namespace detail

/**
 * @brief A std::mutex that holds back the log records of the thread that holds it until that thread
 *        holds no LogDeferringMutex, so no sink runs under a BLASius lock.
 *
 * Lockable, for std::scoped_lock over several.
 */
class LogDeferringMutex {
  public:
    /** @brief Lock, and start holding back this thread's records. */
    void lock() {
        m_.lock();
        ++detail::deferred().depth;
    }
    /** @brief As lock(), when the mutex is free; false otherwise. */
    bool try_lock() {
        if (!m_.try_lock()) { return false; }
        ++detail::deferred().depth;
        return true;
    }
    /** @brief Unlock; the last LogDeferringMutex this thread releases sends what it held back. */
    void unlock() {
        m_.unlock();
        auto& d = detail::deferred();
        if (--d.depth == 0 && !d.pending.empty()) { detail::flushDeferred(); }
    }

  private:
    std::mutex m_;
};

/**
 * @brief Send `parts` (streamed, as with <<) as one record when `level` is enabled.
 *
 * The level check comes first, so a disabled message costs one atomic load
 * and builds no string. Safe to call with BLASius locks held, as long as they
 * are LogDeferringMutexes: the record then waits until the last is released.
 *
 * @code
 * log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE, .slot = denseSlot(false)},
 *     "could not open '", path, "': ", error);
 * @endcode
 *
 * @tparam Parts  Anything with an `operator<<` for std::ostream.
 * @param level   The record's level.
 * @param fields  Its structured fields.
 * @param parts   The message, in pieces.
 */
template <class... Parts>
inline void log(LogLevel level, const LogFields& fields, Parts&&... parts) {
    if (static_cast<int>(level) > static_cast<int>(logLevel())) { return; }
    std::ostringstream os;
    (os << ... << std::forward<Parts>(parts));
    detail::emit(level, fields, std::move(os).str());
}

/**
 * @brief Before std::abort: send the records this thread still holds back.
 *
 * Sent to stderr, not the sink, when the thread holds a BLASius lock, so they are not lost and no
 * sink runs under the lock.
 */
inline void flushLogsBeforeAbort() noexcept {
    try {
        auto& d = detail::deferred();
        if (d.depth == 0) {
            detail::flushDeferred();
            return;
        }
        for (const auto& r : d.pending) {
            detail::printToStderr(r.view());
        }
        d.pending.clear();
    } catch (...) { // NOLINT(bugprone-empty-catch): flushing deferred records must not throw; what is left is dropped
    }
}

/**
 * @brief Set or clear (`fn` null) one tier of the sink.
 *
 * Returns once no delivery that read an older pair is still running, except when called from inside
 * a sink on this thread.
 */
inline void setLogSink(SinkTier tier, blasius_log_fn fn, void* user, std::string object, std::string file) {
    auto& s = detail::sinkState();
    std::unique_lock<std::mutex> lk(s.mu);
    auto& slot = tier == SinkTier::Application ? s.app : s.consumer;
    slot.fn = fn;
    slot.user = fn != nullptr ? user : nullptr;
    slot.object = fn != nullptr ? std::move(object) : std::string{};
    slot.file = fn != nullptr ? std::move(file) : std::string{};
    const std::uint64_t gen = ++s.gen;
    if (s.threadInCall(std::this_thread::get_id())) { return; }
    ++s.waiters;
    s.done.wait(lk, [&] { return !s.olderCallRunning(gen); });
    --s.waiters;
}

/** @brief Which sink tiers are set, and by whom, for blasius_explain. */
inline SinkReport logSinkReport() {
    auto& s = detail::sinkState();
    const std::scoped_lock lk(s.mu);
    SinkReport r;
    r.application = s.app.fn != nullptr;
    r.consumer_default = s.consumer.fn != nullptr;
    r.application_object = s.app.object;
    r.application_file = s.app.file;
    r.consumer_object = s.consumer.object;
    r.consumer_file = s.consumer.file;
    return r;
}

} // namespace blasius

#endif // BLASIUS_UTILS_LOGGING_HPP

// SPDX-License-Identifier: Apache-2.0
/**
 * @file static_registry.cpp
 * @brief The build-time provider registry: blasius_register_provider's
 *        implementation and the queued log it keeps until libblasius is in use.
 *
 * @see static_registry.hpp for why registration may run before libblasius's own
 *      static initialisers (ADR 0003).
 */
#include "static_registry.hpp"

#include <atomic>
#include <memory>
#include <mutex>

#include "logging.hpp"

#ifndef _WIN32
#include <dlfcn.h>
#endif

namespace blasius::providers {

namespace {

/** @brief "lp64" or "ilp64", for log messages. */
const char* widthName(config::IndexWidth w) { return w == config::IndexWidth::ILP64 ? "ilp64" : "lp64"; }

/**
 * @brief Everything registered, and the log messages waiting for libblasius to be in use.
 *
 * Leaked on purpose: registrations live for the process.
 */
struct Registry {
    LogDeferringMutex mtx;
    /** @brief Every registration, in the order they arrived; never removed. */
    std::vector<std::unique_ptr<Registration>> entries;
    /** @brief Info messages, and the Slot each is about, waiting for flushLog(). */
    std::vector<std::pair<std::string, blasius_slot>> pending_log;
};

/**
 * @brief Built by its first caller, which may be a registering constructor that runs before any of
 *        libblasius's own static initialisers.
 */
Registry& registry() {
    static auto* r = new Registry;
    return *r;
}

/** @brief Set by flushLog(): libblasius is in use, so logging is safe. */
std::atomic<bool> g_log_ready{false};

/** @brief Log at Info now, or queue it until flushLog(). */
void infoLocked(Registry& r, std::string message, config::IndexWidth width) {
    const auto slot = denseSlot(width == config::IndexWidth::ILP64);
    if (g_log_ready.load(std::memory_order_acquire)) {
        log(LogLevel::Info, {.event = BLASIUS_LOG_EVENT_PROVIDER_REGISTERED, .slot = slot}, message);
    } else {
        r.pending_log.emplace_back(std::move(message), slot);
    }
}

/** @brief The last component of @p path, for log messages. */
std::string fileName(const std::string& path) {
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

/**
 * @brief The registering object: its path and load address, pinned so that a dlclose never unloads
 *        it (the table points into it).
 */
void locateAndPin(const void* address, Registration& reg) {
#ifndef _WIN32
    Dl_info info{};
    if (address == nullptr || dladdr(address, &info) == 0) { return; }
    reg.base = info.dli_fbase;
    if (info.dli_fname != nullptr) { reg.object = info.dli_fname; }
    if (reg.object.empty()) { return; }
    // The main program fails this NOLOAD open (it is mapped under no name the
    // loader matches), and is never unloaded anyway. The handle is kept: the
    // object stays pinned for the process.
    (void)dlopen(reg.object.c_str(), RTLD_NOLOAD | RTLD_NODELETE | RTLD_LAZY);
#else
    (void)address;
    (void)reg;
#endif
}

} // namespace

void* Registration::find(std::string_view symbol) const {
    if (const auto it = symbols.find(std::string{symbol}); it != symbols.end()) { return it->second; }
    return nullptr;
}

std::string registerProvider(const RegisterRequest& request) {
    auto reg = std::make_unique<Registration>();
    reg->word = std::string{request.word};
    reg->name = reg->word;
    reg->width = request.width;
    reg->prefix = std::string{request.prefix};
    reg->suffix = std::string{request.suffix};
    locateAndPin(request.object, *reg);
    reg->symbols.reserve(request.count);
    for (std::size_t i = 0; i < request.count; ++i) {
        const auto& e = request.table[i];
        if (e.fn == nullptr) { continue; }
        // A name listed twice keeps its first entry.
        if (reg->symbols.emplace(e.name, reinterpret_cast<void*>(e.fn)).second) { ++reg->routines; }
    }

    auto& r = registry();
    std::scoped_lock lk(r.mtx);
    const auto taken = [&](const std::string& name) -> const Registration* {
        for (const auto& e : r.entries) {
            if (e->name == name && e->width == reg->width) { return e.get(); }
        }
        return nullptr;
    };
    if (const auto* first = taken(reg->name); first != nullptr) {
        // Once per object: a second registration from the same one is a no-op.
        for (const auto& e : r.entries) {
            if (e->word == reg->word && e->width == reg->width && e->base == reg->base && e->object == reg->object) { return e->name; }
        }
        const std::string base = reg->word + "@" + (reg->object.empty() ? std::string{"unknown"} : fileName(reg->object));
        reg->name = base;
        for (int n = 2; taken(reg->name) != nullptr; ++n) {
            reg->name = base + "-" + std::to_string(n);
        }
        infoLocked(r,
                   "provider '" + reg->word + "' (" + widthName(reg->width) + ") is registered by both '" + first->object + "' and '" +
                       reg->object + "'; the first keeps the name, the second is '" + reg->name + "'",
                   reg->width);
    }
    infoLocked(r,
               "registered provider '" + reg->name + "' (" + widthName(reg->width) + ", static link) from '" + reg->object +
                   "': " + std::to_string(reg->routines) + " of " + std::to_string(request.count) + " entries linked",
               reg->width);
    std::string name = reg->name;
    r.entries.push_back(std::move(reg));
    return name;
}

const Registration* findRegistration(std::string_view name, config::IndexWidth width) {
    auto& r = registry();
    std::scoped_lock lk(r.mtx);
    for (const auto& e : r.entries) {
        if (e->name == name && e->width == width) { return e.get(); }
    }
    return nullptr;
}

std::vector<const Registration*> registrations() {
    auto& r = registry();
    std::scoped_lock lk(r.mtx);
    std::vector<const Registration*> out;
    out.reserve(r.entries.size());
    for (const auto& e : r.entries) {
        out.push_back(e.get());
    }
    return out;
}

void flushLog() {
    if (g_log_ready.load(std::memory_order_acquire)) { return; }
    auto& r = registry();
    std::vector<std::pair<std::string, blasius_slot>> pending;
    {
        std::scoped_lock lk(r.mtx);
        g_log_ready.store(true, std::memory_order_release);
        pending.swap(r.pending_log);
    }
    for (const auto& [m, slot] : pending) {
        log(LogLevel::Info, {.event = BLASIUS_LOG_EVENT_PROVIDER_REGISTERED, .slot = slot}, m);
    }
}

} // namespace blasius::providers

// SPDX-License-Identifier: Apache-2.0
/**
 * @file static_registry.hpp
 * @brief Providers registered at build time (static link, ADR 0003).
 *
 * A provider linked into a Consumer has no dynamic symbol table to
 * search, so a registration object hands BLASius its table through
 * blasius_register_provider: the (mangled name, address) pairs that
 * runtime load would get from dlsym. Registration makes the provider
 * available by name only; it never makes it Active and sets no Consumer
 * default (ADR 0004).
 *
 * Registration runs from constructors, possibly before libblasius's own
 * static initialisers (constructor order across a static link is
 * unspecified), so the registry is a function-local static, built on its
 * first use whoever calls first, and nothing here logs until the
 * library is in use: messages wait in a queue that flushLog() empties.
 *
 * Registrations are never removed. The registering object is pinned
 * (RTLD_NODELETE), so the addresses stay valid for the process.
 */
#ifndef BLASIUS_PROVIDERS_STATIC_REGISTRY_HPP
#define BLASIUS_PROVIDERS_STATIC_REGISTRY_HPP
#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "blasius/blasius_runtime.h"
#include "provider_config.hpp"

namespace blasius::providers {

/**
 * @brief One registered provider at one width.
 *
 * Immutable once registered.
 */
struct Registration {
    std::string name; /**< selectable name: the word, or `word@<object file name>` for a later duplicate */
    std::string word; /**< the word as registered */
    config::IndexWidth width{config::IndexWidth::LP64};
    std::string prefix; /**< Symbol mangling the table was compiled against */
    std::string suffix;
    std::string object;                             /**< path of the registering object (dladdr); empty when unknown */
    const void* base{nullptr};                      /**< load address of the registering object */
    std::size_t routines{0};                        /**< non-null entries */
    std::unordered_map<std::string, void*> symbols; /**< non-null entries only */

    /** @brief Address of `symbol` (mangled, as the provider defines it), or null. */
    void* find(std::string_view symbol) const;
};

/**
 * @brief One registration, as blasius_register_provider receives it (already validated).
 *
 * `table` holds `count` entries; a null address is a Gap, and a name listed twice keeps its first
 * entry.
 */
struct RegisterRequest {
    std::string_view word;
    config::IndexWidth width;
    std::string_view prefix;
    std::string_view suffix;
    const blasius_symbol* table;
    std::size_t count;
    const void* object;
};

/**
 * @brief Register `request`, pinning its object.
 *
 * Returns the name the provider is selectable by: the word, or `word@<object file name>` when
 * another object registered the word at this width first (logged at Info, naming both). A second
 * registration from the same object changes nothing and returns the first one's name.
 */
std::string registerProvider(const RegisterRequest& request);

/** @brief The registration selectable as `name` at `width`, or null. */
const Registration* findRegistration(std::string_view name, config::IndexWidth width);

/** @brief Every registration so far, in registration order (introspection, tests). */
std::vector<const Registration*> registrations();

/**
 * @brief Emit the log messages registrations queued, and log directly from now on.
 *
 * Called once libblasius is in use (first use, candidate lookup).
 */
void flushLog();

} // namespace blasius::providers

#endif // BLASIUS_PROVIDERS_STATIC_REGISTRY_HPP

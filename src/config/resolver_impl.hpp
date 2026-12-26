// SPDX-License-Identifier: Apache-2.0
/**
 * @file resolver_impl.hpp
 * @brief Internal to the resolver: its state and the helpers its source files share.
 */
#ifndef BLASIUS_CONFIG_RESOLVER_IMPL_HPP
#define BLASIUS_CONFIG_RESOLVER_IMPL_HPP

#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "resolver.hpp"

namespace blasius::config::detail {

/** @brief How specific a key is within one source: `dense.all` < `dense` < `dense.lp64`. */
enum class level : std::uint8_t { all = 0, widthless = 1, specific = 2 };

/** @brief One stored request. */
struct request {
    enum class state : std::uint8_t { active, rejected, conflict };
    std::uint64_t seq = 0;
    source src = source::application; /**< application, env, file or consumer_default */
    field f = field::provider;
    surface surf = surface::dense; /**< slot fields only */
    level lv = level::specific;    /**< slot fields only */
    width wid = width::lp64;       /**< level::specific only */
    std::string text;              /**< canonical value text */
    caller_info caller;
    std::string origin;
    state st = state::active;
    std::string detail;
};

/** @brief Whether a field is per Slot (provider, baseline, auto_order) rather than process-wide. */
[[nodiscard]] constexpr bool is_slot_field(field f) noexcept {
    return f == field::provider || f == field::baseline || f == field::auto_order;
}

/** @brief A message to send once the mutex is released. */
using message = log_entry;

/** @brief A key of the file (and, with the prefix and case change, of the environment). */
struct key_def {
    field f;
    surface surf;
    level lv;
    width wid;
    std::string key;      /**< dotted, e.g. "dense.lp64.provider" */
    std::string env_name; /**< e.g. "BLASIUS_DENSE_LP64_PROVIDER" */
};

/** @brief Every known key, in a fixed order. */
[[nodiscard]] const std::vector<key_def>& key_table();
[[nodiscard]] const key_def* find_key(std::string_view key);

/** @brief The key of one request target, for messages. */
[[nodiscard]] std::string key_name(field f, surface s, level lv, width w);

/**
 * @brief Why a value was refused: the status a request returns, and the reason a rejected env or
 *        file value records.
 */
struct rejection {
    status code = status::bad_value;
    std::string why;
};

/** @brief Canonical text of a provider identity from spec text or a typed spec. */
[[nodiscard]] expected<std::string, rejection> check_spec(const provider_spec& spec, bool is_baseline, level lv, bool lib_ok);
[[nodiscard]] expected<std::string, rejection> canon_provider_text(std::string_view text, bool is_baseline, level lv, bool lib_ok);
/** @brief Canonical text of any non-provider field from its text form. */
[[nodiscard]] expected<std::string, rejection> canon_other(field f, std::string_view text);

struct scope {
    bool is_slot = false;
    surface surf = surface::dense;
    width wid = width::lp64;
    bool frozen = false;
    std::uint64_t frozen_seq = 0;
    width default_width = width::lp64; /**< what width-less keys target */
};

/** @brief Whether one Slot's configuration is frozen, and when. */
struct slot_state {
    bool frozen = false;
    std::uint64_t seq = 0;
    width default_width = width::lp64;
};

/** @brief A config file or config text injected by the application. */
struct injected {
    bool is_file = false;
    std::string value; /**< path or text */
    caller_info who;
};

} // namespace blasius::config::detail

namespace blasius::config {

/** @brief The resolver's state, behind its mutex (resolver.cpp, resolver_sources.cpp). */
struct resolver::state {
    /** @brief Empty state reading the sources `o` names. */
    explicit state(resolver_options o);

    resolver_options opt;
    mutable std::mutex mu;
    std::vector<detail::request> reqs;
    std::uint64_t seq = 0;
    bool loaded = false;
    std::optional<detail::injected> inj;
    bool proc_frozen = false;
    std::uint64_t proc_seq = 0;
    detail::slot_state slots[2][2];
    std::vector<std::string> notes;

    // resolver.cpp
    /** @brief The scope a Slot's fields merge in. */
    detail::scope slot_scope(surface s, width w) const;
    /** @brief The scope the process-wide fields merge in. */
    detail::scope process_scope() const;
    /** @brief Record one request; the other add_* normalise into this. */
    outcome add(tier t, field f, surface s, detail::level lv, width w, std::string canon, const caller_info& who,
                std::vector<detail::message>& out);
    /** @brief Record a provider or baseline request (a whole Provider spec). */
    outcome add_provider(field f, tier t, slot sl, const provider_spec& spec, const caller_info& who, std::vector<detail::message>& out);
    /** @brief Record a request for a field given as canonical text. */
    outcome add_other(tier t, field f, std::string_view text, const caller_info& who, std::vector<detail::message>& out);
    /** @brief Record a request given as a dotted key and its text. */
    outcome add_text(tier t, std::string_view key, std::string_view value, const caller_info& who, std::vector<detail::message>& out);
    /** @brief The `default_width` the sources resolve to. */
    width merged_default_width() const;
    /** @brief Freeze the process-wide fields (first use). */
    void freeze_process(std::vector<detail::message>& out);
    /** @brief Freeze one Slot's fields (its first use). */
    void freeze_slot(surface s, width w, std::vector<detail::message>& out);
    /** @brief A Slot's resolved fields, with provenance. */
    slot_config build_slot(surface s, width w, bool log_shadowed, std::vector<detail::message>& out) const;
    /** @brief The process-wide resolved fields, with provenance. */
    process_config build_process(bool log_shadowed, std::vector<detail::message>& out) const;

    // resolver_sources.cpp
    /** @brief Read the environment and the config file, once; the mutex is held. */
    void load_locked(std::vector<detail::message>& out);
    /** @brief Store a validated environment or file request. */
    void add_source_request(source src, const detail::key_def& kd, std::string canon, std::string origin);
    /** @brief Record an environment or file request as rejected (it is listed, never applied). */
    void reject_source_request(source src, const detail::key_def& kd, std::string value, std::string origin, std::string why,
                               std::vector<detail::message>& out);
    /** @brief Validate `value` for `kd` and store it as an env or file request. */
    void ingest(source src, const detail::key_def& kd, std::string_view value, const std::string& origin,
                std::vector<detail::message>& out);
    /** @brief Read the `BLASIUS_*` environment. */
    void load_env(std::vector<detail::message>& out);
    /** @brief Read the config file (injected, `BLASIUS_CONFIG`, or the installed one). */
    void load_file(std::vector<detail::message>& out);
};

namespace detail {

/** @brief Merge one field in one scope. */
struct merge_result {
    const request* win = nullptr;
    std::vector<shadowed_request> shadowed;
};
/** @brief Pick the winning request for one field in one scope, and the ones that lost. */
[[nodiscard]] merge_result merge_field(const std::vector<request>& reqs, field f, const scope& sc);

/**
 * @brief Send the messages a call produced to the sink, with no lock held. A sink must not take the
 *        caller down, so what it throws stops here.
 * @return How many messages were lost to a throwing sink.
 */
std::size_t send(const log_sink& sink, const std::vector<message>& messages) noexcept;

/** @brief A request as text, for logs. */
[[nodiscard]] std::string describe_request(const request& r);
/** @brief A Slot field's resolved value as text. */
[[nodiscard]] std::string slot_field_text(const slot_config& c, field f);
/** @brief A process-wide field's resolved value as text. */
[[nodiscard]] std::string process_field_text(const process_config& c, field f);
/** @brief The environment variable for a dotted key (`dense.lp64.provider` -> `BLASIUS_DENSE_LP64_PROVIDER`). */
[[nodiscard]] std::string env_name_of(std::string_view key);
/** @brief Whether text is a provider word in the spec grammar. */
[[nodiscard]] bool is_provider_word(std::string_view w);
/** @brief Split a comma-separated list at every comma (no escapes: the lists it splits hold words). */
[[nodiscard]] std::vector<std::string> split_commas(std::string_view text);

} // namespace detail
} // namespace blasius::config

#endif // BLASIUS_CONFIG_RESOLVER_IMPL_HPP

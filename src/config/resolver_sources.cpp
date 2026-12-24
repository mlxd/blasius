// SPDX-License-Identifier: Apache-2.0
/**
 * @file resolver_sources.cpp
 * @brief The resolver's sources: the environment (with its deprecated aliases) and the config file,
 *        read once at first use.
 */
#include <algorithm>

#include "blasius_toml.hpp"
#include "resolver_impl.hpp"

namespace blasius::config {

using detail::find_key;
using detail::key_def;
using detail::level;
using detail::message;

void resolver::state::load_locked(std::vector<message>& out) {
    if (loaded) { return; }
    loaded = true;
    load_env(out);
    load_file(out);
}

void resolver::state::add_source_request(source src, const key_def& kd, std::string canon, std::string origin) {
    detail::request r;
    r.seq = ++seq;
    r.src = src;
    r.f = kd.f;
    r.surf = kd.surf;
    r.lv = kd.lv;
    r.wid = kd.wid;
    r.text = std::move(canon);
    r.origin = std::move(origin);
    reqs.push_back(std::move(r));
}

void resolver::state::reject_source_request(source src, const key_def& kd, std::string value, std::string origin, std::string why,
                                            std::vector<message>& out) {
    out.push_back({.lv = log_level::warning, .text = origin + ": " + why + "; entry ignored", .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED});
    detail::request r;
    r.seq = ++seq;
    r.src = src;
    r.f = kd.f;
    r.surf = kd.surf;
    r.lv = kd.lv;
    r.wid = kd.wid;
    r.text = std::move(value);
    r.origin = std::move(origin);
    r.st = detail::request::state::rejected;
    r.detail = std::move(why);
    reqs.push_back(std::move(r));
}

void resolver::state::ingest(source src, const key_def& kd, std::string_view value, const std::string& origin, std::vector<message>& out) {
    auto canon = (kd.f == field::provider || kd.f == field::baseline)
        ? detail::canon_provider_text(value, kd.f == field::baseline, kd.lv, opt.lib_key_ok)
        : detail::canon_other(kd.f, value);
    if (!canon) {
        reject_source_request(src, kd, std::string(value), origin, std::move(canon.error().why), out);
        return;
    }
    add_source_request(src, kd, std::move(*canon), origin);
}

void resolver::state::load_env(std::vector<message>& out) {
    const auto get = [&](const char* name) -> std::optional<std::string> {
        const char* v = opt.getenv_fn(name);
        // An empty value is the same as unset (BLASIUS_CONFIG is read separately).
        if (v == nullptr || *v == '\0') { return std::nullopt; }
        return std::string(v);
    };

    std::vector<std::string> present;
    for (const auto& kd : detail::key_table()) {
        if (const auto v = get(kd.env_name.c_str())) {
            present.push_back(kd.env_name);
            ingest(source::env, kd, *v, kd.env_name, out);
        }
    }
    const auto has = [&](const char* name) { return std::ranges::find(present, name) != present.end(); };

    // Deprecated names, kept until the API is standardised.
    const auto lib = get("BLASIUS_BLAS_LIB");
    const auto prefix = get("BLASIUS_BLAS_PREFIX");
    const auto suffix = get("BLASIUS_BLAS_SUFFIX");
    const auto deprecated = [&](const char* old_name, const std::string& use) {
        out.push_back({
            .lv = log_level::info,
            .text = std::string(old_name) + " is deprecated; use " + use,
            .event = BLASIUS_LOG_EVENT_CONFIG_DEPRECATED,
        });
    };
    if (lib) { deprecated("BLASIUS_BLAS_LIB", "BLASIUS_DENSE_PROVIDER"); }
    if (prefix) { deprecated("BLASIUS_BLAS_PREFIX", "BLASIUS_DENSE_PROVIDER with prefix="); }
    if (suffix) { deprecated("BLASIUS_BLAS_SUFFIX", "BLASIUS_DENSE_PROVIDER with suffix="); }
    if (lib || prefix || suffix) {
        std::string origin;
        const std::pair<const char*, const std::optional<std::string>*> olds[] = {
            {"BLASIUS_BLAS_LIB",    &lib   },
            {"BLASIUS_BLAS_PREFIX", &prefix},
            {"BLASIUS_BLAS_SUFFIX", &suffix},
        };
        for (const auto& [n, v] : olds) {
            if (*v) { origin += (origin.empty() ? "" : "+") + std::string(n); }
        }
        const key_def& kd = *find_key("dense.provider");
        if (has("BLASIUS_DENSE_PROVIDER")) {
            out.push_back({
                .lv = log_level::info,
                .text = origin + " ignored: BLASIUS_DENSE_PROVIDER is set",
                .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
            });
        } else {
            provider_spec s;
            if (lib) {
                if (lib->find('/') != std::string::npos) {
                    s.path = *lib;
                } else {
                    s.lib = *lib;
                }
            }
            if (prefix) { s.prefix = *prefix; }
            if (suffix) { s.suffix = *suffix; }
            auto canon = detail::check_spec(s, false, level::widthless, opt.lib_key_ok);
            if (!canon) {
                reject_source_request(source::env, kd, lib ? *lib : std::string{}, origin,
                                      canon.error().code == status::incomplete_identity
                                          ? "BLASIUS_BLAS_LIB is not set, so the identity is incomplete"
                                          : std::move(canon.error().why),
                                      out);
            } else {
                add_source_request(source::env, kd, std::move(*canon), origin);
            }
        }
    }

    if (const auto iw = get("BLASIUS_INDEX_WIDTH")) {
        deprecated("BLASIUS_INDEX_WIDTH", "BLASIUS_DEFAULT_WIDTH");
        if (has("BLASIUS_DEFAULT_WIDTH")) {
            out.push_back({
                .lv = log_level::info,
                .text = "BLASIUS_INDEX_WIDTH ignored: BLASIUS_DEFAULT_WIDTH is set",
                .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
            });
        } else {
            ingest(source::env, *find_key("default_width"), *iw, "BLASIUS_INDEX_WIDTH", out);
        }
    }

    const auto backend = get("BLASIUS_SPARSE_BACKEND");
    const auto mkl_lib = get("BLASIUS_SPARSE_MKL_LIB");
    if (backend) { deprecated("BLASIUS_SPARSE_BACKEND", "BLASIUS_SPARSE_PROVIDER"); }
    if (mkl_lib) { deprecated("BLASIUS_SPARSE_MKL_LIB", "BLASIUS_SPARSE_PROVIDER (a path, or lib=)"); }
    if (backend || mkl_lib) {
        const key_def& kd = *find_key("sparse.provider");
        std::string origin = backend ? "BLASIUS_SPARSE_BACKEND" : "BLASIUS_SPARSE_MKL_LIB";
        if (backend && mkl_lib) { origin += "+BLASIUS_SPARSE_MKL_LIB"; }
        if (has("BLASIUS_SPARSE_PROVIDER")) {
            out.push_back({
                .lv = log_level::info,
                .text = origin + " ignored: BLASIUS_SPARSE_PROVIDER is set",
                .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
            });
        } else if (!backend) {
            out.push_back({
                .lv = log_level::info,
                .text = "BLASIUS_SPARSE_MKL_LIB has no effect without BLASIUS_SPARSE_BACKEND=mkl",
                .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
            });
        } else if (*backend == "mkl" && mkl_lib) {
            provider_spec s;
            if (mkl_lib->find('/') != std::string::npos) {
                s.path = *mkl_lib;
            } else {
                s.lib = *mkl_lib;
            }
            auto canon = detail::check_spec(s, false, level::widthless, opt.lib_key_ok);
            if (!canon) {
                reject_source_request(source::env, kd, *mkl_lib, origin, std::move(canon.error().why), out);
            } else {
                add_source_request(source::env, kd, std::move(*canon), origin);
            }
        } else {
            ingest(source::env, kd, *backend, origin, out);
        }
    }

    if (get("BLASIUS_THREADING")) {
        out.push_back({
            .lv = log_level::warning,
            .text = "BLASIUS_THREADING is deprecated and ignored: thread control is detected when a provider "
                    "loads. Use threading= or omp= in the provider spec if needed.",
            .event = BLASIUS_LOG_EVENT_CONFIG_DEPRECATED,
        });
    }
    // Reserved for text forms of the log sink: not implemented.
    if (get("BLASIUS_LOG_SINK")) {
        out.push_back({
            .lv = log_level::warning,
            .text = "BLASIUS_LOG_SINK is reserved, not implemented; it is ignored (set a sink with blasius_set_log_sink)",
            .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
        });
    }
}

void resolver::state::load_file(std::vector<message>& out) {
    std::string text;
    std::string label; // names the file in origins
    bool have = false;

    if (inj) {
        if (inj->is_file) {
            label = inj->value;
            have = opt.read_file(label, text);
            if (!have) {
                out.push_back({
                    .lv = log_level::warning,
                    .text = "cannot read config file '" + label + "'; no file is used",
                    .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
                });
            }
        } else {
            label = "<injected>";
            text = inj->value;
            have = true;
        }
    } else if (const char* c = opt.getenv_fn("BLASIUS_CONFIG"); c != nullptr) {
        // An empty value means no file at all, and step 2 is not tried.
        if (*c != '\0') {
            label = c;
            have = opt.read_file(label, text);
            if (!have) {
                out.push_back({
                    .lv = log_level::warning,
                    .text = "cannot read BLASIUS_CONFIG file '" + label + "'; no file is used",
                    .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
                });
            }
        }
    } else {
        // Step 2: the one directory the build named, else next to the installed library. Never the
        // current directory, and $HOME or /etc only when something above or the build names it.
        if (opt.build_config_dir) {
            label = std::string{*opt.build_config_dir} + "/blasius.toml";
            have = opt.read_file(label, text);
        } else if (const std::string dir = opt.library_dir(); !dir.empty() && dir[0] == '/') {
            label = dir + "/../etc/blasius/blasius.toml";
            have = opt.read_file(label, text);
        }
    }
    if (!have) { return; }

    toml::document doc;
    const toml::error err = toml::parse(text, doc);
    if (!err) {
        out.push_back({
            .lv = log_level::warning,
            .text =
                label + ":" + std::to_string(err.line) + ": " + err.message + " (" + toml::to_string(err.code) + "); config file ignored",
            .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
        });
        return;
    }
    for (const auto& e : doc.entries) {
        const std::string origin = label + ":" + std::to_string(e.line);
        const key_def* kd = find_key(e.key);
        if (kd == nullptr) {
            // `log_sink` is reserved for text forms of the log sink.
            out.push_back({
                .lv = log_level::warning,
                .text = e.key == "log_sink" ? origin +
                        ": log_sink is reserved, not implemented; entry ignored (set a sink with "
                        "blasius_set_log_sink)"
                                            : origin + ": unknown key '" + e.key + "'; entry ignored",
                .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
            });
            continue;
        }
        const toml::value& v = e.val;
        std::string value;
        const char* expected = nullptr;
        switch (kd->f) {
            case field::auto_order:
                if (v.type == toml::kind::string_array) {
                    for (std::size_t i = 0; i < v.items.size(); ++i) {
                        value += (i == 0 ? "" : ",") + v.items[i];
                    }
                } else {
                    expected = "expected an array of provider words";
                }
                break;
            case field::threads:
                if (v.type == toml::kind::integer) {
                    value = std::to_string(v.number);
                } else {
                    expected = "expected an integer";
                }
                break;
            case field::adapter_pin_libs:
                if (v.type == toml::kind::string) {
                    value = v.text;
                } else if (v.type == toml::kind::string_array) {
                    for (std::size_t i = 0; i < v.items.size(); ++i) {
                        value += (i == 0 ? "" : ",") + v.items[i];
                    }
                } else {
                    expected = "expected a string or an array of strings";
                }
                break;
            case field::preload:
                if (v.type == toml::kind::string) {
                    value = v.text;
                } else if (v.type == toml::kind::string_array) {
                    for (std::size_t i = 0; i < v.items.size(); ++i) {
                        value += (i == 0 ? "" : ",") + v.items[i];
                    }
                    if (v.items.empty()) { value = "none"; }
                } else {
                    expected = "expected a string or an array of strings";
                }
                break;
            default:
                if (v.type == toml::kind::string) {
                    value = v.text;
                } else {
                    expected = "expected a string";
                }
                break;
        }
        if (expected != nullptr) {
            reject_source_request(source::file, *kd, "", origin, expected, out);
            continue;
        }
        ingest(source::file, *kd, value, origin, out);
    }
}

} // namespace blasius::config

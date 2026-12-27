// SPDX-License-Identifier: Apache-2.0
/**
 * @file module.cpp
 * @brief The `blasius._blasius` extension module (ADR 0005).
 *
 * It binds the header-only C++ wrapper (blasius.hpp) and nothing else,
 * so the Python API mirrors the C++ one name for name and is checked by
 * the compiler: the enums, `provider_spec`, `set_<field>` and
 * `default_<field>`, config injection, `explain`, per-Slot
 * introspection, coverage, the per-routine query, the three lookups,
 * `load_all` and the thread endpoint; the log sink (`set_log_sink`,
 * `default_log_sink`, `log_record`) and the LAPACKE `info` helpers. There
 * are no BLAS or LAPACK call wrappers, and no sparse calls.
 *
 * Python spellings:
 * - A call whose C++ result is `expected<status, status>` returns the
 *   `blasius.status`, success or not, except the three invalid-input
 *   statuses (`incomplete_identity`, `unknown_key`, `bad_value`), which
 *   raise `blasius.ConfigError`. A call with a value returns the value,
 *   or that status in its place; lookups return the address as an int.
 * - `provider_spec` owns its strings and is immutable; the provider
 *   setters take one, or its fields as keywords
 *   (`default_provider(dense_lp64, name="mkl")`).
 * - A C++ keyword spelled with a trailing underscore keeps it (`auto_`),
 *   and so does a Python one (`preload.global_`).
 * - `explain()` with no argument covers every field, keyed by the config
 *   file's key ("dense.lp64.provider", "threads").
 *
 * Caller attribution (ADR 0004): every
 * configuration request hands the calling Python module's `__name__`
 * and `__file__` to blasius_private_attribute_next first, because
 * dladdr from here finds this extension, not the Python code.
 *
 * The module holds no Python-side state beyond the sink callables the C
 * layer delivers to. Every call into libblasius releases the GIL first,
 * because a log record it emits takes the GIL on the logging thread, and
 * a sink set waits for deliveries in flight. Under a free-threaded
 * CPython it is built with nanobind FREE_THREADED and doesn't need the
 * GIL.
 */
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/string_view.h>
#include <nanobind/stl/vector.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <blasius/blasius.hpp>
#include <blasius/blasius_lapack_info.h>

#include "blasius_private.h"

namespace nb = nanobind;
using namespace nb::literals;

namespace {

using blasius::status;

/**
 * @brief Run `f` with the GIL released and return its result.
 *
 * Every call into libblasius that can log goes through this: a record reaches
 * the forwarding sink, which takes the GIL, so a thread that kept the GIL while it waited for
 * libblasius could deadlock against a delivery on another thread (a sink set waits for the
 * deliveries in flight). `f` must not touch Python objects. Under a free-threaded CPython this
 * only detaches the thread, which lets a stop-the-world pause proceed.
 */
template <class F>
auto nogil(F&& f) {
    const nb::gil_scoped_release release;
    return std::forward<F>(f)();
}

// ================================================================ errors ====

/** @brief The statuses that mean the input was invalid: the only ones that raise. */
[[nodiscard]] bool is_invalid_input(status s) noexcept {
    return s == status::incomplete_identity || s == status::unknown_key || s == status::bad_value;
}

/** @brief Raise blasius.ConfigError("<what>: <status>", status). */
[[noreturn]] void raise_config_error(std::string_view what, status s) {
    const nb::object cls = nb::module_::import_("blasius._errors").attr("ConfigError");
    std::string msg(what);
    msg += ": ";
    msg += blasius::status_string(s);
    const nb::object exc = cls(nb::str(msg.data(), msg.size()), s);
    PyErr_SetObject(cls.ptr(), exc.ptr());
    throw nb::python_error();
}

/** @brief A status-only result: the status, or ConfigError for invalid input. */
nb::object status_result(std::string_view what, const blasius::expected<status, status>& r) {
    if (r) { return nb::cast(*r); }
    if (is_invalid_input(r.error())) { raise_config_error(what, r.error()); }
    return nb::cast(r.error());
}

/**
 * @brief A result with a value: the value (through `convert`), or the status in its place, or
 *        ConfigError for invalid input.
 */
template <class T, class Convert>
nb::object value_result(std::string_view what, blasius::expected<T, status>&& r, Convert&& convert) {
    if (r) { return convert(std::move(*r)); }
    if (is_invalid_input(r.error())) { raise_config_error(what, r.error()); }
    return nb::cast(r.error());
}

/** @brief value_result() with the value cast to Python as it is. */
template <class T>
nb::object value_result(std::string_view what, blasius::expected<T, status>&& r) {
    return value_result(what, std::move(r), [](T&& v) { return nb::cast(std::move(v)); });
}

// ==================================================== caller attribution ====

/** @brief `globals[key]` as text, when it is a str. */
std::optional<std::string> global_text(PyObject* globals, const char* key) {
#if defined(Py_LIMITED_API) && Py_LIMITED_API + 0 < 0x030D0000
    PyObject* v = PyDict_GetItemString(globals, key); // borrowed; never raises
    if (v == nullptr) { return std::nullopt; }
    const nb::object value = nb::borrow(v);
#else
    PyObject* v = nullptr;
    if (PyDict_GetItemStringRef(globals, key, &v) <= 0) {
        PyErr_Clear();
        return std::nullopt;
    }
    const nb::object value = nb::steal(v);
#endif
    if (!PyUnicode_Check(value.ptr())) { return std::nullopt; }
    Py_ssize_t n = 0;
    const char* s = PyUnicode_AsUTF8AndSize(value.ptr(), &n);
    if (s == nullptr) {
        PyErr_Clear();
        return std::nullopt;
    }
    return std::string(s, static_cast<std::size_t>(n));
}

/**
 * @brief Scope guard: the configuration request made in this scope is attributed to the calling
 *        Python module.
 *
 * Attributes the configuration request made in this scope to the calling
 * Python module (its `__name__` and `__file__`), through the private C entry
 * point, and clears the attribution again on the way out: a request the
 * wrapper refuses before reaching the C layer must not leave it for the next
 * request on this thread.
 */
class attribute_to_caller {
  public:
    /** @brief Read the calling frame's `__name__` and `__file__` and hand them to the C layer. */
    attribute_to_caller() {
#if defined(Py_LIMITED_API) && Py_LIMITED_API + 0 < 0x030D0000
        PyObject* globals = PyEval_GetGlobals(); // borrowed; the calling frame's
        if (globals == nullptr) { return; }
#else
        const nb::object owner = nb::steal(PyEval_GetFrameGlobals());
        if (!owner.is_valid()) {
            PyErr_Clear();
            return;
        }
        PyObject* globals = owner.ptr();
#endif
        const auto module = global_text(globals, "__name__");
        const auto file = global_text(globals, "__file__");
        if (module || file) { blasius_private_attribute_next(module ? module->c_str() : nullptr, file ? file->c_str() : nullptr); }
    }
    /** @brief Clear the attribution, whether or not the request reached the C layer. */
    ~attribute_to_caller() { blasius_private_attribute_next(nullptr, nullptr); }
    attribute_to_caller(const attribute_to_caller&) = delete;
    attribute_to_caller& operator=(const attribute_to_caller&) = delete;
    attribute_to_caller(attribute_to_caller&&) = delete;
    attribute_to_caller& operator=(attribute_to_caller&&) = delete;
};

// ========================================================= provider spec ====

/**
 * @brief `blasius.provider_spec`: blasius::provider_spec with owned strings.
 *
 * Read-only once made, so threads can share one without a lock.
 */
struct py_spec {
    std::optional<std::string> name{};
    std::optional<std::string> path{};
    std::optional<std::string> lib{};
    std::optional<std::string> prefix{};
    std::optional<std::string> suffix{};
    std::optional<std::string> fortran_prefix{};
    std::optional<std::string> fortran_suffix{};
    std::optional<::blasius::binding> binding{};
    std::optional<::blasius::lapacke> lapacke{};
    std::optional<::blasius::omp> omp{};
    std::optional<::blasius::threading> threading{};
    std::optional<::blasius::backend> backend{};
    std::optional<::blasius::fortran_returns> fortran_returns{};
    std::optional<::blasius::cblas> cblas{};

    bool operator==(const py_spec&) const = default;

    /** @brief The wrapper's spec, viewing this one's strings. */
    [[nodiscard]] blasius::provider_spec view() const {
        const auto v = [](const std::optional<std::string>& s) -> std::optional<std::string_view> {
            if (!s) { return std::nullopt; }
            return std::string_view(*s);
        };
        return {.name = v(name),
                .path = v(path),
                .lib = v(lib),
                .prefix = v(prefix),
                .suffix = v(suffix),
                .fortran_prefix = v(fortran_prefix),
                .fortran_suffix = v(fortran_suffix),
                .binding = binding,
                .lapacke = lapacke,
                .omp = omp,
                .threading = threading,
                .backend = backend,
                .fortran_returns = fortran_returns,
                .cblas = cblas};
    }

    /** @brief A copy of the wrapper's spec that owns its strings. */
    [[nodiscard]] static py_spec own(const blasius::provider_spec& s) {
        const auto o = [](const std::optional<std::string_view>& v) -> std::optional<std::string> {
            if (!v) { return std::nullopt; }
            return std::string(*v);
        };
        return {o(s.name), o(s.path), o(s.lib), o(s.prefix), o(s.suffix), o(s.fortran_prefix), o(s.fortran_suffix),
                s.binding, s.lapacke, s.omp,    s.threading, s.backend,   s.fortran_returns,   s.cblas};
    }
};

/** @brief The spec a provider setter was given: `spec`, or its fields as keywords. */
py_spec spec_from(const py_spec* spec, const nb::kwargs& kwargs) {
    if (spec != nullptr) {
        if (kwargs.size() != 0) { throw nb::type_error("pass a provider_spec or its fields as keywords, not both"); }
        return *spec;
    }
    return nb::cast<py_spec>(nb::type<py_spec>()(**kwargs));
}

// ================================================================ binding ====

constexpr blasius::slot kSlots[] = {blasius::dense_lp64, blasius::dense_ilp64, blasius::sparse_lp64, blasius::sparse_ilp64};

/** @brief The config file key of a Slot: "dense.lp64". */
std::string slot_key(blasius::slot s) {
    switch (s) {
        case blasius::dense_lp64: return "dense.lp64";
        case blasius::dense_ilp64: return "dense.ilp64";
        case blasius::dense_all: return "dense.all";
        case blasius::sparse_lp64: return "sparse.lp64";
        case blasius::sparse_ilp64: return "sparse.ilp64";
        case blasius::sparse_all: return "sparse.all";
    }
    return "?";
}

/**
 * @brief A `__repr__` listing `fields`: "name(a=..., b=...)".
 *
 * An enum member shows as `type.member`, not as Python's <type.member: n>.
 */
template <class T>
void def_repr(nb::class_<T>& c, const char* name, std::initializer_list<const char*> fields) {
    const std::vector<const char*> names(fields);
    c.def("__repr__", [name, names](nb::handle self) {
        const nb::object enum_type = nb::module_::import_("enum").attr("Enum");
        std::string out = std::string(name) + "(";
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (i != 0) { out += ", "; }
            const nb::object v = self.attr(names[i]);
            out += names[i];
            out += "=";
            out += nb::isinstance(v, enum_type) ? nb::str(v).c_str() : nb::repr(v).c_str();
        }
        out += ")";
        return out;
    });
}

/** @brief Bind the C++ wrapper's enums (status, slot, width, field, route, ...) under the same names. */
void bind_enums(nb::module_& m) {
    nb::enum_<status>(m, "status", "What a BLASius call reports.")
        .value("ok", status::ok)
        .value("incomplete_identity", status::incomplete_identity)
        .value("unknown_key", status::unknown_key)
        .value("bad_value", status::bad_value)
        .value("buffer_too_small", status::buffer_too_small)
        .value("shadowed", status::shadowed)
        .value("already_resolved", status::already_resolved)
        .value("swapped_with_bypass", status::swapped_with_bypass)
        .value("library_not_found", status::library_not_found)
        .value("symbol_not_found", status::symbol_not_found)
        .value("no_provider", status::no_provider)
        .value("unsupported", status::unsupported)
        .value("provider_failure", status::provider_failure)
        .value("isolation_failed", status::isolation_failed)
        .value("refused_same_names_both_widths", status::refused_same_names_both_widths)
        .value("refused_openmp_family", status::refused_openmp_family)
        .value("internal_error", status::internal_error)
        .value("unserved", status::unserved);

    nb::enum_<blasius::slot>(m, "slot", "A Slot (a Surface and index width), or both widths of a Surface (`*_all`).")
        .value("dense_lp64", blasius::dense_lp64)
        .value("dense_ilp64", blasius::dense_ilp64)
        .value("dense_all", blasius::dense_all)
        .value("sparse_lp64", blasius::sparse_lp64)
        .value("sparse_ilp64", blasius::sparse_ilp64)
        .value("sparse_all", blasius::sparse_all)
        .export_values();

    nb::enum_<blasius::width>(m, "width", "An index width.").value("lp64", blasius::width::lp64).value("ilp64", blasius::width::ilp64);

    nb::enum_<blasius::binding>(m, "binding", "Binding mode.")
        .value("runtime_load", blasius::binding::runtime_load)
        .value("dynamic_link", blasius::binding::dynamic_link)
        .value("static_link", blasius::binding::static_link)
        .value("preload", blasius::binding::preload);
    nb::enum_<blasius::lapacke>(m, "lapacke", "Where LAPACKE comes from.")
        .value("auto_", blasius::lapacke::auto_)
        .value("native", blasius::lapacke::native)
        .value("adapter", blasius::lapacke::adapter);
    nb::enum_<blasius::cblas>(m, "cblas", "Where CBLAS comes from.")
        .value("auto_", blasius::cblas::auto_)
        .value("native", blasius::cblas::native)
        .value("adapter", blasius::cblas::adapter);
    nb::enum_<blasius::omp>(m, "omp", "OpenMP runtime family.")
        .value("gnu", blasius::omp::gnu)
        .value("llvm", blasius::omp::llvm)
        .value("intel", blasius::omp::intel)
        .value("none", blasius::omp::none);
    nb::enum_<blasius::threading>(m, "threading", "Threading variant.")
        .value("threaded", blasius::threading::threaded)
        .value("serial", blasius::threading::serial);
    nb::enum_<blasius::backend>(m, "backend", "Reserved: CPU is the only Backend.").value("cpu", blasius::backend::cpu);
    nb::enum_<blasius::fortran_returns>(m, "fortran_returns", "How a provider's Fortran-style functions return their result (None: gnu).")
        .value("gnu", blasius::fortran_returns::gnu)
        .value("intel", blasius::fortran_returns::intel)
        .value("f2c", blasius::fortran_returns::f2c);

    nb::enum_<blasius::on_missing>(m, "on_missing", "What a call to a Gap does, dense or sparse.")
        .value("baseline", blasius::on_missing::baseline)
        .value("abort", blasius::on_missing::abort);
    nb::enum_<blasius::sparse_on_missing>(m, "sparse_on_missing",
                                          "What sparse does when a provider can't serve something; unset, it follows on_missing.")
        .value("baseline", blasius::sparse_on_missing::baseline)
        .value("abort", blasius::sparse_on_missing::abort)
        .value("status", blasius::sparse_on_missing::status);
    nb::enum_<blasius::fortran_unserved>(
        m, "fortran_unserved", "What a Fortran LAPACK routine that nothing serves does: report through its INFO argument, or abort.")
        .value("info", blasius::fortran_unserved::info)
        .value("abort", blasius::fortran_unserved::abort);
    nb::enum_<blasius::nancheck>(m, "nancheck", "LAPACKE's NaN check on input matrices.")
        .value("on", blasius::nancheck::on)
        .value("off", blasius::nancheck::off);
    nb::enum_<blasius::row_major>(m, "row_major", "How row-major LAPACKE calls are served by a provider without them.")
        .value("exact", blasius::row_major::exact)
        .value("fast", blasius::row_major::fast);
    nb::enum_<blasius::load>(m, "load", "When providers open.").value("lazy", blasius::load::lazy).value("eager", blasius::load::eager);
    nb::enum_<blasius::preload>(m, "preload", "`preload` flags, combined with `|`; `none` turns the source off.", nb::is_flag())
        .value("none", blasius::preload::none)
        .value("named", blasius::preload::named)
        .value("global_", blasius::preload::global);

    nb::enum_<blasius::field>(m, "field", "The configuration fields.")
        .value("provider", blasius::field::provider)
        .value("baseline", blasius::field::baseline)
        .value("auto_order", blasius::field::auto_order)
        .value("threads", blasius::field::threads)
        .value("on_missing", blasius::field::on_missing)
        .value("nancheck", blasius::field::nancheck)
        .value("row_major", blasius::field::row_major)
        .value("load", blasius::field::load)
        .value("log", blasius::field::log)
        .value("preload", blasius::field::preload)
        .value("log_sink", blasius::field::log_sink)
        .value("default_width", blasius::field::default_width)
        .value("adapter_pin_libs", blasius::field::adapter_pin_libs)
        .value("sparse_on_missing", blasius::field::sparse_on_missing)
        .value("fortran_unserved", blasius::field::fortran_unserved);
    nb::enum_<blasius::source>(m, "source", "Where a field's value came from.")
        .value("application", blasius::source::application)
        .value("env", blasius::source::env)
        .value("file", blasius::source::file)
        .value("consumer_default", blasius::source::consumer_default)
        .value("default_search", blasius::source::default_search)
        .value("auto_", blasius::source::auto_);
    nb::enum_<blasius::shadow_reason>(m, "shadow_reason", "Why a request did not win.")
        .value("lower_tier", blasius::shadow_reason::lower_tier)
        .value("conflict", blasius::shadow_reason::conflict)
        .value("late", blasius::shadow_reason::late)
        .value("rejected", blasius::shadow_reason::rejected);

    nb::enum_<blasius::thread_control>(m, "thread_control", "The thread-control family of a provider.")
        .value("unknown", blasius::thread_control::unknown)
        .value("none", blasius::thread_control::none)
        .value("openblas", blasius::thread_control::openblas)
        .value("mkl", blasius::thread_control::mkl)
        .value("openmp", blasius::thread_control::openmp)
        .value("aocl", blasius::thread_control::aocl)
        .value("accelerate", blasius::thread_control::accelerate);

    nb::enum_<blasius::control_kind>(m, "control_kind", "What a provider does with the requested thread count.")
        .value("none", blasius::control_kind::none)
        .value("count", blasius::control_kind::count)
        .value("on_off", blasius::control_kind::on_off);
    nb::enum_<blasius::route>(m, "route", "How a dense routine is reached on one width.")
        .value("native", blasius::route::native)
        .value("adapter", blasius::route::adapter)
        .value("gap_baseline", blasius::route::gap_baseline)
        .value("unserved", blasius::route::unserved)
        .value("baseline_adapter", blasius::route::baseline_adapter);
}

/** @brief Bind `provider_spec`: immutable, owning its strings, built from keywords or parsed from text. */
void bind_provider_spec(nb::module_& m) {
    using opt_str = std::optional<std::string>;
    nb::class_<py_spec> c(m, "provider_spec",
                          "One provider identity. Every field is optional (None: not stated); \"\" states the empty string. "
                          "Read-only once made.");
    c.def(
        "__init__",
        [](py_spec* self, opt_str name, opt_str path, opt_str lib, opt_str prefix, opt_str suffix, opt_str fortran_prefix,
           opt_str fortran_suffix, std::optional<blasius::binding> binding, std::optional<blasius::lapacke> lapacke,
           std::optional<blasius::omp> omp, std::optional<blasius::threading> threading, std::optional<blasius::backend> backend,
           std::optional<blasius::fortran_returns> fortran_returns, std::optional<blasius::cblas> cblas) {
            new (self) py_spec{std::move(name),
                               std::move(path),
                               std::move(lib),
                               std::move(prefix),
                               std::move(suffix),
                               std::move(fortran_prefix),
                               std::move(fortran_suffix),
                               binding,
                               lapacke,
                               omp,
                               threading,
                               backend,
                               fortran_returns,
                               cblas};
        },
        nb::kw_only(), "name"_a = nb::none(), "path"_a = nb::none(), "lib"_a = nb::none(), "prefix"_a = nb::none(), "suffix"_a = nb::none(),
        "fortran_prefix"_a = nb::none(), "fortran_suffix"_a = nb::none(), "binding"_a = nb::none(), "lapacke"_a = nb::none(),
        "omp"_a = nb::none(), "threading"_a = nb::none(), "backend"_a = nb::none(), "fortran_returns"_a = nb::none(),
        "cblas"_a = nb::none());
    c.def_ro("name", &py_spec::name, "A provider word, or \"auto\".")
        .def_ro("path", &py_spec::path, "Contains '/'; opened as given.")
        .def_ro("lib", &py_spec::lib, "A leaf name for the loader's search.")
        .def_ro("prefix", &py_spec::prefix)
        .def_ro("suffix", &py_spec::suffix)
        .def_ro("fortran_prefix", &py_spec::fortran_prefix)
        .def_ro("fortran_suffix", &py_spec::fortran_suffix)
        .def_ro("binding", &py_spec::binding)
        .def_ro("lapacke", &py_spec::lapacke)
        .def_ro("omp", &py_spec::omp)
        .def_ro("threading", &py_spec::threading)
        .def_ro("backend", &py_spec::backend)
        .def_ro("fortran_returns", &py_spec::fortran_returns)
        .def_ro("cblas", &py_spec::cblas);
    c.def_static(
        "parse",
        [](std::string_view text) {
            std::vector<char> storage(text.size() + 1);
            return value_result("provider_spec.parse", blasius::provider_spec::parse(text, storage),
                                [](blasius::provider_spec&& s) { return nb::cast(py_spec::own(s)); });
        },
        "text"_a, "Parse spec text (\"mkl,threading=serial\"). ConfigError for text that is not a spec.");
    c.def(
        "to_string", [](const py_spec& s) { return value_result("provider_spec.to_string", s.view().to_string()); },
        "The spec as text, escaping commas. ConfigError for a spec with no identity or an invalid one.");
    c.def("__eq__", [](const py_spec& a, const py_spec& b) { return a == b; }, nb::is_operator());
    def_repr(c, "provider_spec",
             {"name", "path", "lib", "prefix", "suffix", "fortran_prefix", "fortran_suffix", "binding", "lapacke", "omp", "threading",
              "backend", "fortran_returns", "cblas"});
}

/** @brief Bind the read-only result types (provenance, slot_info, coverage, ...) with a readable `__repr__`. */
void bind_results(nb::module_& m) {
    nb::class_<blasius::caller> caller(m, "caller", "The object a programmatic request came from.");
    caller.def_ro("object", &blasius::caller::object, "The calling shared object or executable, or the Python module name.")
        .def_ro("file", &blasius::caller::file, "The calling Python source file; None for C and C++ callers.");
    def_repr(caller, "caller", {"object", "file"});

    nb::class_<blasius::shadowed> shadowed(m, "shadowed", "A request that lost.");
    shadowed.def_ro("source", &blasius::shadowed::source)
        .def_ro("value", &blasius::shadowed::value)
        .def_ro("caller", &blasius::shadowed::caller)
        .def_ro("origin", &blasius::shadowed::origin)
        .def_ro("reason", &blasius::shadowed::reason)
        .def_ro("detail", &blasius::shadowed::detail);
    def_repr(shadowed, "shadowed", {"source", "value", "caller", "origin", "reason", "detail"});

    nb::class_<blasius::provenance> provenance(m, "provenance", "Where one field's value came from.");
    provenance.def_ro("value", &blasius::provenance::value)
        .def_ro("source", &blasius::provenance::source)
        .def_ro("caller", &blasius::provenance::caller)
        .def_ro("origin", &blasius::provenance::origin)
        .def_ro("shadowed", &blasius::provenance::shadowed);
    def_repr(provenance, "provenance", {"value", "source", "caller", "origin", "shadowed"});

    nb::class_<blasius::isolation_report> isolation(m, "isolation_report",
                                                    "What provider isolation did when the Active provider was first prepared.");
    isolation.def_ro("primed", &blasius::isolation_report::primed)
        .def_ro("rebound", &blasius::isolation_report::rebound)
        .def_ro("initialised", &blasius::isolation_report::initialised)
        .def_ro("prepare_ns", &blasius::isolation_report::prepare_ns);
    def_repr(isolation, "isolation_report", {"primed", "rebound", "initialised", "prepare_ns"});

    nb::class_<blasius::slot_info> info(m, "slot_info", "One Slot.");
    info.def_ro("active", &blasius::slot_info::active)
        .def_ro("provider_name", &blasius::slot_info::provider_name)
        .def_ro("library_path", &blasius::slot_info::library_path)
        .def_ro("prefix", &blasius::slot_info::prefix)
        .def_ro("suffix", &blasius::slot_info::suffix)
        .def_ro("binding", &blasius::slot_info::binding)
        .def_ro("thread_control", &blasius::slot_info::thread_control)
        .def_ro("control_kind", &blasius::slot_info::control_kind)
        .def_ro("serving_runtime", &blasius::slot_info::serving_runtime)
        .def_ro("backend", &blasius::slot_info::backend)
        .def_ro("swap_count", &blasius::slot_info::swap_count)
        .def_ro("last_failure_status", &blasius::slot_info::last_failure_status)
        .def_ro("last_failure", &blasius::slot_info::last_failure)
        .def_ro("isolation", &blasius::slot_info::isolation);
    def_repr(info, "slot_info",
             {"active", "provider_name", "library_path", "prefix", "suffix", "binding", "thread_control", "control_kind", "serving_runtime",
              "backend", "swap_count", "last_failure_status", "last_failure", "isolation"});

    nb::class_<blasius::routine_route> rr(m, "routine_route", "Which provider serves one routine, and by which route.");
    rr.def_ro("routine", &blasius::routine_route::routine)
        .def_ro("route", &blasius::routine_route::route)
        .def_ro("provider", &blasius::routine_route::provider);
    def_repr(rr, "routine_route", {"routine", "route", "provider"});

    nb::class_<blasius::coverage> cov(m, "coverage", "The Active provider's coverage of a dense Slot.");
    cov.def_ro("active_provider", &blasius::coverage::active_provider)
        .def_ro("baseline_provider", &blasius::coverage::baseline_provider)
        .def_ro("routine_count", &blasius::coverage::routine_count)
        .def_ro("native_count", &blasius::coverage::native_count)
        .def_ro("adapter_count", &blasius::coverage::adapter_count)
        .def_ro("gaps", &blasius::coverage::gaps);
    def_repr(cov, "coverage", {"active_provider", "baseline_provider", "routine_count", "native_count", "adapter_count", "gaps"});

    nb::class_<blasius::bypass> bypass(m, "bypass", "A Consumer whose standard names bind straight to another object.");
    bypass.def_ro("consumer", &blasius::bypass::consumer)
        .def_ro("object", &blasius::bypass::object)
        .def_ro("routines", &blasius::bypass::routines);
    def_repr(bypass, "bypass", {"consumer", "object", "routines"});

    nb::class_<blasius::slot_status> ss(m, "slot_status", "One Slot's outcome of load_all.");
    ss.def_ro("slot", &blasius::slot_status::slot).def_ro("status", &blasius::slot_status::status);
    def_repr(ss, "slot_status", {"slot", "status"});

    nb::class_<blasius::build_info> bi(m, "build_info", "What this libblasius was built with, and the run-time state it bound.");
    bi.def_ro("lapacke_adapter", &blasius::build_info::lapacke_adapter, "Whether the LAPACKE Adapter is built in.")
        .def_ro("adapter_pin_slots", &blasius::build_info::adapter_pin_slots,
                "Compiled-in pinned Adapter entry slots per width; 0 without the Adapter.")
        .def_prop_ro(
            "adapter_pin_slots_used",
            [](const blasius::build_info& b) { return nb::make_tuple(b.adapter_pin_slots_used[0], b.adapter_pin_slots_used[1]); },
            "Slots assigned so far, per width: a tuple (lp64, ilp64).")
        .def_ro("adapter_pin_cap", &blasius::build_info::adapter_pin_cap,
                "Slots per width at run time, at most: 64; 0 without the Adapter.");
    def_repr(bi, "build_info", {"lapacke_adapter", "adapter_pin_slots", "adapter_pin_slots_used", "adapter_pin_cap"});
}

/**
 * @brief set_<field> and default_<field> of a provider-identity field: (slot, spec) or (slot,
 *        **fields).
 */
template <class Fn>
void def_spec_setter(nb::module_& m, const char* name, Fn fn, const char* doc) {
    m.def(
        name,
        [name, fn](blasius::slot s, const py_spec* spec, nb::kwargs kwargs) {
            const py_spec sp = spec_from(spec, kwargs);
            const attribute_to_caller who;
            return status_result(name, nogil([&] { return fn(s, sp.view()); }));
        },
        "slot"_a, "spec"_a.none() = nb::none(), "kwargs"_a, doc);
}

/** @brief set_<field> and default_<field> of a field taking one value. */
template <class T, class Fn>
void def_setter(nb::module_& m, const char* name, Fn fn, const char* arg, const char* doc) {
    m.def(
        name,
        [name, fn](T v) {
            const attribute_to_caller who;
            return status_result(name, nogil([&] { return fn(v); }));
        },
        nb::arg(arg), doc);
}

/** @brief Bind the configuration requests: the `set_<field>` / `default_<field>` pairs, config injection and explain. */
void bind_configuration(nb::module_& m) {
    def_spec_setter(m, "set_provider", &blasius::set_provider,
                    "Application override of the provider of `slot`; after resolution, a Swap. Returns the status.");
    def_spec_setter(m, "default_provider", &blasius::default_provider,
                    "Consumer default of the provider of `slot`. Returns the status (already_resolved after resolution).");
    def_spec_setter(m, "set_baseline", &blasius::set_baseline, "Application override of the Baseline provider of `slot`.");
    def_spec_setter(m, "default_baseline", &blasius::default_baseline, "Consumer default of the Baseline provider of `slot`.");

    for (const auto& [name, fn] : {
             std::pair{"set_auto_order",     &blasius::set_auto_order    },
             std::pair{"default_auto_order", &blasius::default_auto_order}
    }) {
        m.def(
            name,
            [name, fn](blasius::slot s, const std::vector<std::string>& words) {
                const std::vector<std::string_view> views(words.begin(), words.end());
                const attribute_to_caller who;
                return status_result(name, nogil([&] { return fn(s, views); }));
            },
            "slot"_a, "words"_a, "The Best-available search order of `slot`: provider words (not \"auto\").");
    }

    for (const auto& [name, fn] : {
             std::pair{"set_adapter_pin_libs",     &blasius::set_adapter_pin_libs    },
             std::pair{"default_adapter_pin_libs", &blasius::default_adapter_pin_libs}
    }) {
        m.def(
            name,
            [name, fn](const std::vector<std::string>& paths) {
                const std::vector<std::string_view> views(paths.begin(), paths.end());
                const attribute_to_caller who;
                return status_result(name, nogil([&] { return fn(views); }));
            },
            "paths"_a,
            "The runtime pin libraries: shared libraries that add pinned Adapter entry slots, opened when a lookup first "
            "needs a slot. An empty list clears the field at this tier.");
    }

    def_setter<int>(m, "set_threads", &blasius::set_threads, "n", "Application override of the requested thread count (0 or more).");
    def_setter<int>(m, "default_threads", &blasius::default_threads, "n", "Consumer default of the requested thread count.");
    def_setter<blasius::on_missing>(m, "set_on_missing", &blasius::set_on_missing, "value", "Application override of on_missing.");
    def_setter<blasius::on_missing>(m, "default_on_missing", &blasius::default_on_missing, "value", "Consumer default of on_missing.");
    def_setter<blasius::sparse_on_missing>(m, "set_sparse_on_missing", &blasius::set_sparse_on_missing, "value",
                                           "Application override of sparse.on_missing, which wins over on_missing for sparse.");
    def_setter<blasius::sparse_on_missing>(m, "default_sparse_on_missing", &blasius::default_sparse_on_missing, "value",
                                           "Consumer default of sparse.on_missing.");
    def_setter<blasius::fortran_unserved>(m, "set_fortran_unserved", &blasius::set_fortran_unserved, "value",
                                          "Application override of fortran.unserved.");
    def_setter<blasius::fortran_unserved>(m, "default_fortran_unserved", &blasius::default_fortran_unserved, "value",
                                          "Consumer default of fortran.unserved.");
    def_setter<blasius::nancheck>(m, "set_nancheck", &blasius::set_nancheck, "value", "Application override of nancheck.");
    def_setter<blasius::nancheck>(m, "default_nancheck", &blasius::default_nancheck, "value", "Consumer default of nancheck.");
    def_setter<blasius::row_major>(m, "set_row_major", &blasius::set_row_major, "value", "Application override of row_major.");
    def_setter<blasius::row_major>(m, "default_row_major", &blasius::default_row_major, "value", "Consumer default of row_major.");
    def_setter<blasius::load>(m, "set_load", &blasius::set_load, "value", "Application override of load.");
    def_setter<blasius::load>(m, "default_load", &blasius::default_load, "value", "Consumer default of load.");
    def_setter<std::string_view>(m, "set_log", &blasius::set_log, "level",
                                 "Application override of the log level (\"error\", \"warning\", \"info\", \"debug\").");
    def_setter<std::string_view>(m, "default_log", &blasius::default_log, "level", "Consumer default of the log level.");
    def_setter<blasius::preload>(m, "set_preload", &blasius::set_preload, "flags", "Application override of preload.");
    def_setter<blasius::preload>(m, "default_preload", &blasius::default_preload, "flags", "Consumer default of preload.");
    def_setter<std::string_view>(m, "set_config_file", &blasius::set_config_file, "path",
                                 "Use this config file in place of discovery (Application only, before first use).");
    def_setter<std::string_view>(m, "set_config_text", &blasius::set_config_text, "text",
                                 "Use this config text in place of discovery (Application only, before first use).");

    m.def(
        "explain", [](blasius::field f, blasius::slot s) { return value_result("explain", nogil([&] { return blasius::explain(f, s); })); },
        "field"_a, "slot"_a, "Where `field` of `slot` gets its value (`slot` is ignored for a process-wide field).");
    m.def(
        "explain",
        []() {
            nb::dict out;
            const auto one = [&out](const std::string& key, blasius::field f, blasius::slot s) {
                out[nb::str(key.c_str())] = value_result("explain", nogil([&] { return blasius::explain(f, s); }));
            };
            for (const blasius::slot s : kSlots) {
                one(slot_key(s) + ".provider", blasius::field::provider, s);
                one(slot_key(s) + ".baseline", blasius::field::baseline, s);
                one(slot_key(s) + ".auto_order", blasius::field::auto_order, s);
            }
            const std::pair<const char*, blasius::field> process[] = {
                {"threads",           blasius::field::threads          },
                {"on_missing",        blasius::field::on_missing       },
                {"sparse.on_missing", blasius::field::sparse_on_missing},
                {"fortran.unserved",  blasius::field::fortran_unserved },
                {"nancheck",          blasius::field::nancheck         },
                {"row_major",         blasius::field::row_major        },
                {"load",              blasius::field::load             },
                {"log",               blasius::field::log              },
                {"preload",           blasius::field::preload          },
                {"default_width",     blasius::field::default_width    },
                {"adapter_pin_libs",  blasius::field::adapter_pin_libs },
            };
            for (const auto& [key, f] : process) {
                one(key, f, blasius::dense_lp64);
            }
            return out;
        },
        "Every field: a dict from the config file key (\"dense.lp64.provider\", \"threads\") to its provenance.");
}

/** @brief Bind the run-time queries and actions: introspection, coverage, lookups, `load_all` and the thread endpoint. */
void bind_runtime(nb::module_& m) {
    const auto address = [](blasius::symbol s) { return nb::cast(reinterpret_cast<std::uintptr_t>(s.get())); };

    m.def(
        "get_slot_info", [](blasius::slot s) { return value_result("get_slot_info", nogil([&] { return blasius::get_slot_info(s); })); },
        "slot"_a, "What `slot` (one Slot, not `*_all`) is now; never resolves it.");
    m.def(
        "get_bypasses", [](blasius::slot s) { return value_result("get_bypasses", nogil([&] { return blasius::get_bypasses(s); })); },
        "slot"_a, "The Bypasses found at dense `slot`'s most recent publish.");
    m.def(
        "scan_bypasses", [](blasius::slot s) { return value_result("scan_bypasses", nogil([&] { return blasius::scan_bypasses(s); })); },
        "slot"_a, "The Bypasses at dense `slot`'s width among all modules loaded now, linked to BLASius or not.");
    m.def(
        "get_coverage", [](blasius::slot s) { return value_result("get_coverage", nogil([&] { return blasius::get_coverage(s); })); },
        "slot"_a, "Coverage of the Active provider of dense `slot`; never resolves an empty Slot.");
    m.def(
        "get_route",
        [](std::string_view routine, blasius::width w) {
            return value_result("get_route", nogil([&] { return blasius::get_route(routine, w); }));
        },
        "routine"_a, "width"_a, "The route of one dispatched routine on dense `width`.");

    m.def(
        "lookup",
        [address](std::string_view routine, blasius::width w) {
            return value_result("lookup", nogil([&] { return blasius::lookup(routine, w); }), address);
        },
        "routine"_a, "width"_a,
        "Spec lookup: the address (an int) of what dispatch would call now for `routine` on `width`. Resolves an empty Slot.");
    m.def(
        "lookup_raw",
        [address](std::string_view name, blasius::width w) {
            return value_result("lookup_raw", nogil([&] { return blasius::lookup_raw(name, w); }), address);
        },
        "name"_a, "width"_a, "Raw lookup: the address of `name`, verbatim, in the Active provider of dense `width`.");
    m.def(
        "lookup_named",
        [address](const py_spec& spec, blasius::width w, std::string_view routine) {
            return value_result("lookup_named", nogil([&] { return blasius::lookup_named(spec.view(), w, routine); }), address);
        },
        "spec"_a, "width"_a, "routine"_a,
        "Named lookup: the address of `routine` in the provider `spec` names, prepared but not published.");

    m.def(
        "get_build_info", []() { return value_result("get_build_info", nogil([&] { return blasius::get_build_info(); })); },
        "What this libblasius was built with: the LAPACKE Adapter and its pinned entry pool.");
    m.def(
        "load_all", []() { return value_result("load_all", nogil([&] { return blasius::load_all(); })); },
        "Open, now, the Active and Baseline provider of every configured Slot; one slot_status per configured Slot.");

    m.def(
        "set_num_threads", [](int n) { return status_result("set_num_threads", nogil([&] { return blasius::set_num_threads(n); })); },
        "n"_a,
        "The Application override of threads: one requested count, delivered on every thread that calls through BLASius. 0 is the physical "
        "cores "
        "in the CPU affinity mask.");
    m.def(
        "get_num_threads", []() { return nogil([] { return blasius::get_num_threads(); }); },
        "The requested thread count (the resolved one for a request of 0), 0 when none was requested; never asks a provider.");
    m.def(
        "get_effective_num_threads", []() { return nogil([] { return blasius::get_effective_num_threads(); }); },
        "The thread limit a tool should report, never 0: the requested count, else the Active provider's own count as the calling "
        "thread sees it, else the physical cores in the CPU affinity mask. Read-only; never loads a provider.");

    m.def(
        "status_string", [](status s) { return std::string(blasius::status_string(s)); }, "s"_a,
        "A short, static, lower-case name for a status.");

    // Private: the lib dir of an installed provider wheel for discovery by word
    // (blasius/__init__.py hands in scipy-openblas32, scipy-openblas64 and mkl).
    m.def(
        "_set_discovery_dir",
        [](const std::string& word, blasius::width w, const std::optional<std::string>& dir) {
            return static_cast<status>(
                blasius_private_set_discovery_dir(word.c_str(), static_cast<blasius_width>(w), dir ? dir->c_str() : nullptr));
        },
        "word"_a, "width"_a, "dir"_a.none());
}

// ============================================================== log sink ====

/**
 * @brief `blasius.log_record`: one log record, with owned strings, as a Python sink receives it.
 *
 * The C record's pointers are valid only during the sink call, so the strings are copied. An
 * absent routine, provider or baseline is None.
 */
struct py_log_record {
    blasius::log_level level{};
    blasius::log_event event{};
    std::optional<blasius::slot> slot{};
    std::optional<std::string> routine{};
    std::optional<std::string> provider{};
    std::optional<std::string> baseline{};
    std::string message{};
};

/** @brief A string view as an optional string: None when the C record had no such string. */
std::optional<std::string> owned(std::string_view v) {
    if (v.data() == nullptr) { return std::nullopt; }
    return std::string(v);
}

/** @brief An event this build does not know is `other` (the enum only grows, blasius_config.h). */
blasius::log_event known_event(blasius::log_event e) noexcept {
    const int v = static_cast<int>(e);
    return v >= static_cast<int>(blasius::log_event::other) && v <= static_cast<int>(blasius::log_event::provider_registered)
        ? e
        : blasius::log_event::other;
}

/**
 * @brief The C++ sink behind a Python callable: takes the GIL, builds the record object, calls it.
 *
 * Runs on whichever thread logged, including a C++ thread that never touched Python, so it
 * attaches the thread with nanobind's gil_scoped_acquire (PyGILState_Ensure, which is also what
 * a free-threaded build needs). It never lets anything escape into C: a callable that raises, or
 * a failure to build the record, drops that one record. After the interpreter began to finalise
 * it does nothing, because a thread must not try to attach then.
 *
 * Copyable (a std::function holds it); the copies share the callable, which is destroyed with
 * the GIL held whichever thread frees the last copy.
 */
class py_sink {
  public:
    /** @brief Hold `callable`. */
    explicit py_sink(nb::handle callable) :
        fn_(new nb::object(nb::borrow(callable)), [](nb::object* o) {
            if (nb::is_alive()) {
                const nb::gil_scoped_acquire gil;
                delete o;
            } // else: leaked on purpose, the interpreter is going away
        }) {}

    /** @brief Deliver one record. */
    void operator()(const blasius::log_record& r) const noexcept {
        try {
            if (!nb::is_alive()) { return; }
            const nb::gil_scoped_acquire gil;
            try {
                py_log_record rec{r.level,           known_event(r.event),  r.slot, owned(r.routine), owned(r.provider),
                                  owned(r.baseline), std::string(r.message)};
                (*fn_)(nb::cast(std::move(rec)));
            } catch (nb::python_error&) { // NOLINT(bugprone-empty-catch): a sink that raises drops its record
            } catch (...) {               // NOLINT(bugprone-empty-catch): nothing may escape into C
            }
            if (PyErr_Occurred() != nullptr) { PyErr_Clear(); }
        } catch (...) { // NOLINT(bugprone-empty-catch): nothing may escape into C
        }
    }

  private:
    std::shared_ptr<nb::object> fn_; /**< the Python callable, freed under the GIL */
};

/**
 * @brief set_log_sink / default_log_sink: install `sink` (None clears the tier).
 *
 * The C layer's set waits for the deliveries in flight, and a delivery waits for the GIL, so the
 * set runs with the GIL released.
 */
template <class Set, class Clear>
nb::object install_sink(const char* name, nb::handle sink, Set set, Clear clear) {
    if (!sink.is_none() && PyCallable_Check(sink.ptr()) == 0) {
        throw nb::type_error("a log sink is a callable taking one record, or None");
    }
    const attribute_to_caller who;
    if (sink.is_none()) {
        return status_result(name, nogil([&] { return clear(); }));
    }
    py_sink ps(sink);
    return status_result(name, nogil([&] { return set(std::move(ps)); }));
}

/** @brief Bind the log record, its enums, and the two sink setters. */
void bind_log_sink(nb::module_& m) {
    nb::enum_<blasius::log_level>(m, "log_level", "The level of a log record.")
        .value("error", blasius::log_level::error)
        .value("warning", blasius::log_level::warning)
        .value("info", blasius::log_level::info)
        .value("debug", blasius::log_level::debug);

    nb::enum_<blasius::log_event>(m, "log_event", "What a log record is about; a value this build does not know reads as `other`.")
        .value("other", blasius::log_event::other)
        .value("provider_substituted", blasius::log_event::provider_substituted)
        .value("gap_routed", blasius::log_event::gap_routed)
        .value("unserved", blasius::log_event::unserved)
        .value("config_ignored", blasius::log_event::config_ignored)
        .value("consumer_default_conflict", blasius::log_event::consumer_default_conflict)
        .value("duplicate_instance", blasius::log_event::duplicate_instance)
        .value("xerbla", blasius::log_event::xerbla)
        .value("config_shadowed", blasius::log_event::config_shadowed)
        .value("config_deprecated", blasius::log_event::config_deprecated)
        .value("provider_opened", blasius::log_event::provider_opened)
        .value("provider_unavailable", blasius::log_event::provider_unavailable)
        .value("provider_incomplete", blasius::log_event::provider_incomplete)
        .value("no_provider", blasius::log_event::no_provider)
        .value("swap", blasius::log_event::swap)
        .value("bypass", blasius::log_event::bypass)
        .value("auto_search", blasius::log_event::auto_search)
        .value("thread_control", blasius::log_event::thread_control)
        .value("sparse_declined", blasius::log_event::sparse_declined)
        .value("provider_registered", blasius::log_event::provider_registered);

    nb::class_<py_log_record> c(m, "log_record", "One log record, as a sink receives it: a snapshot that outlives the call.");
    c.def_ro("level", &py_log_record::level, "How severe (`log_level`).")
        .def_ro("event", &py_log_record::event, "What it is about (`log_event`).")
        .def_ro("slot", &py_log_record::slot, "The Slot it concerns, or None.")
        .def_ro("routine", &py_log_record::routine, "E.g. \"dgetrf\", or None.")
        .def_ro("provider", &py_log_record::provider, "The provider it concerns (spec text or library path), or None.")
        .def_ro("baseline", &py_log_record::baseline, "The Baseline provider involved, or None.")
        .def_ro("message", &py_log_record::message, "The human text, without the \"blasius[level]: \" prefix.");
    def_repr(c, "log_record", {"level", "event", "slot", "routine", "provider", "baseline", "message"});

    m.def(
        "set_log_sink",
        [](nb::handle sink) {
            return install_sink(
                "set_log_sink", sink, [](py_sink&& s) { return blasius::set_log_sink(std::move(s)); },
                [] { return blasius::set_log_sink(nullptr); });
        },
        "sink"_a.none(),
        "Application override of where log records go: `sink(record)` for each record, on any thread. "
        "None clears this tier, which brings back the forwarding sink `import blasius` installed. Returns the status.");
    m.def(
        "default_log_sink",
        [](nb::handle sink) {
            return install_sink(
                "default_log_sink", sink, [](py_sink&& s) { return blasius::default_log_sink(std::move(s)); },
                [] { return blasius::default_log_sink(nullptr); });
        },
        "sink"_a.none(),
        "Consumer default of where log records go. `import blasius` installs one that forwards to "
        "`logging.getLogger(\"blasius\")`; this replaces it, and None leaves no default (records go to the C stderr). "
        "Returns the status.");
}

/** @brief Bind the LAPACKE `info` helpers (blasius_lapack_info.h). */
void bind_lapack_info(nb::module_& m) {
    m.attr("LAPACK_INFO_UNSERVED") = nb::int_(static_cast<std::int64_t>(BLASIUS_LAPACK_INFO_UNSERVED));
    m.def(
        "lapack_info_is_blasius", [](std::int64_t info) { return blasius::lapack_info_is_blasius(info); }, "info"_a,
        "Whether a LAPACKE `info` lies in the band BLASius reserves.");
    m.def(
        "lapack_info_status", [](std::int64_t info) { return blasius::lapack_info_status(info); }, "info"_a,
        "The `status` a reserved-band `info` stands for: `status.unserved` for LAPACK_INFO_UNSERVED, `status.ok` outside the band.");
}

} // namespace

NB_MODULE(_blasius, m) {
    const std::string_view version = blasius::version();
    m.attr("__version__") = nb::str(version.data(), version.size());
    bind_enums(m);
    bind_provider_spec(m);
    bind_results(m);
    bind_configuration(m);
    bind_runtime(m);
    bind_log_sink(m);
    bind_lapack_info(m);
}

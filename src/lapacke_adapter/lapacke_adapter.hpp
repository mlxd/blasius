// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapacke_adapter.hpp
 * @brief LAPACKE Adapter: netlib LAPACKE 3.12.1 compiled over a provider's
 *        Fortran-style LAPACK.
 *
 * The Adapter serves the LAPACKE Surface for a provider that ships
 * Fortran LAPACK but no LAPACKE (Accelerate's `$NEWLAPACK`). It has no
 * LAPACK of its own: netlib's C wrappers are compiled twice (32- and
 * 64-bit lapack_int), renamed and hidden, and every Fortran call they
 * make goes through a thunk into a FortranTable.
 *
 * A FortranTable belongs to one (provider, width) and serves both
 * Fortran Adapters: its slots hold the provider's LAPACK routines
 * (this Adapter) and BLAS routines (the CBLAS Adapter,
 * src/cblas_adapter), and one per-thread binding (BoundTable) serves
 * both Adapters' calls. It carries the
 * provider's Fortran return convention (ADR 0012): the thunk of a
 * Fortran function with a REAL or COMPLEX result calls the variant
 * that matches it (under f2c, ?lange returns a double even in single
 * precision). It is filled lazily
 * through a Resolver callback (dlsym in production) and each slot is
 * immutable once filled. A caller binds a table to its thread for the
 * duration of one LAPACKE call (BoundTable) and calls the Adapter's
 * entry point; the thunks read the bound table.
 *
 * Whether a routine can be served is decided from a build-time map of
 * the Fortran routines each LAPACKE routine reaches: a routine whose
 * Fortran routines the provider lacks is a Gap (available() == false).
 *
 * Routing calls into the Adapter (per-routine route selection and
 * composite entries) is the dispatch layer's job, not this module's.
 */
#ifndef BLASIUS_LAPACKE_ADAPTER_LAPACKE_ADAPTER_HPP
#define BLASIUS_LAPACKE_ADAPTER_LAPACKE_ADAPTER_HPP
#include <functional>
#include <memory>
#include <span>
#include <string_view>

#include "fortran_mangling.hpp"
#include "provider_config.hpp"

namespace blasius::lapacke_adapter {

using config::IndexWidth;

/** @brief Looks a provider symbol up by its mangled name; nullptr when absent. */
using Resolver = std::function<void*(const char* symbol)>;

/** @brief Resolver over a dlopen() handle. */
Resolver dlsymResolver(void* handle);

/**
 * @brief Fortran symbol table for one (provider, width).
 *
 * Never exported. Lookups are lock-free; a slot is resolved on first use and
 * never changes afterwards, so concurrent readers are safe.
 */
class FortranTable {
  public:
    /**
     * @brief An empty table for one provider at one width; nothing is resolved until first use.
     * @param width    The index width of the provider's Fortran routines.
     * @param mangling How the provider spells a Fortran routine's symbol.
     * @param resolve  Looks a mangled symbol up in the provider; kept for the table's lifetime.
     * @param returns  The provider's Fortran return convention (ADR 0012).
     */
    FortranTable(IndexWidth width, config::FortranMangling mangling, Resolver resolve,
                 config::FortranReturns returns = config::FortranReturns::Gnu);
    /** @brief Destroys the slots; the provider library itself stays loaded. */
    ~FortranTable();
    FortranTable(const FortranTable&) = delete;
    FortranTable& operator=(const FortranTable&) = delete;
    FortranTable(FortranTable&&) = delete;
    FortranTable& operator=(FortranTable&&) = delete;

    /** @brief The index width of the provider's routines. */
    [[nodiscard]] IndexWidth width() const noexcept { return width_; }
    /** @brief How the provider spells a Fortran routine's symbol. */
    [[nodiscard]] const config::FortranMangling& mangling() const noexcept { return mangling_; }
    /** @brief How the provider's Fortran functions return their result. */
    [[nodiscard]] config::FortranReturns returns() const noexcept { return returns_; }

    /**
     * @brief Provider address of Fortran routine `base` ("dgetrf", "dgemm"), or nullptr when the
     *        provider lacks it or `base` is neither a LAPACK routine of the LAPACKE Adapter nor a
     *        BLAS routine of the CBLAS Adapter.
     */
    [[nodiscard]] void* routine(std::string_view base) const;

    /** @brief Same, by LAPACK slot (the generated fortran_routines.inc order). */
    [[nodiscard]] void* slot(int index) const;

    /** @brief Same, by BLAS slot (cblas_adapter::blas::kNames order). */
    [[nodiscard]] void* blas(int index) const;

  private:
    struct Slots;
    IndexWidth width_;
    config::FortranMangling mangling_;
    config::FortranReturns returns_;
    Resolver resolve_;
    std::unique_ptr<Slots> slots_;
};

/** @brief Whether the Adapter builds `lapacke_name` ("LAPACKE_dgesv", "LAPACKE_dgesv_work"). */
[[nodiscard]] bool builds(std::string_view lapacke_name);

/** @brief Every LAPACKE routine the Adapter builds, sorted. */
[[nodiscard]] std::span<const std::string_view> routines();

/**
 * @brief Fortran routines `lapacke_name` reaches (build-time map); empty if the Adapter does not
 *        build it.
 */
[[nodiscard]] std::span<const std::string_view> fortranDeps(std::string_view lapacke_name);

/**
 * @brief Adapter-or-Gap check: true when the Adapter builds `lapacke_name` and the table's provider
 *        has every Fortran routine it reaches.
 */
[[nodiscard]] bool available(const FortranTable& table, std::string_view lapacke_name);

/** @brief A LAPACKE entry point, type-erased: cast it to the routine's own signature to call it. */
using Entry = void (*)();

/**
 * @brief The Adapter's entry point for `lapacke_name` at `width`, to be cast to the LAPACKE
 *        signature of that width; nullptr if the Adapter does not build it.
 *
 * Call it only inside a BoundTable for a table of the same width.
 *
 * @code
 * const BoundTable bind{table};
 * auto* fn = reinterpret_cast<lapack_int (*)(int, lapack_int, lapack_int, double*, lapack_int,
 *                                            lapack_int*, double*, lapack_int)>(
 *     entry(IndexWidth::LP64, "LAPACKE_dgesv"));
 * const lapack_int info = fn(LAPACK_ROW_MAJOR, n, nrhs, a, lda, ipiv, b, ldb);
 * @endcode
 */
[[nodiscard]] Entry entry(IndexWidth width, std::string_view lapacke_name);

/**
 * @brief Binds `table` as the Fortran provider of this thread's Adapter calls at the table's width,
 *        for the lifetime of the guard (restoring the previous binding afterwards).
 */
class BoundTable {
  public:
    /** @brief Bind @p table at its width; it must outlive the guard. */
    explicit BoundTable(const FortranTable& table);
    /** @brief Put back the binding this guard replaced. */
    ~BoundTable();
    BoundTable(const BoundTable&) = delete;
    BoundTable& operator=(const BoundTable&) = delete;
    BoundTable(BoundTable&&) = delete;
    BoundTable& operator=(BoundTable&&) = delete;

  private:
    IndexWidth width_;
    const FortranTable* previous_;
};

/**
 * @brief BoundTable's two halves, for an entry that keeps no guard object (the pinned Adapter
 *        entries): bind `table` to this thread at its width and return the binding it replaces,
 *        which restoreTable() puts back.
 */
[[nodiscard]] const FortranTable* bindTable(const FortranTable& table) noexcept;
/** @brief Undo bindTable(): bind @p previous (which may be null) at @p width again. */
void restoreTable(IndexWidth width, const FortranTable* previous) noexcept;

/**
 * @brief The table bound to this thread at `width`, or nullptr.
 *
 * The one per-thread binding: the CBLAS Adapter's wrappers read it too (cblas_adapter.hpp).
 */
[[nodiscard]] const FortranTable* bound(IndexWidth width) noexcept;

/**
 * @brief The Adapter's NaN-check flag, shared by both widths.
 *
 * Default as netlib: on, unless the LAPACKE_NANCHECK environment variable is "0" (read once).
 */
[[nodiscard]] bool nancheck();
/** @brief Set the flag (the config wiring calls this when `nancheck` is set). */
void setNancheck(bool on);
/** @brief Drop a set value and return to the netlib default. */
void clearNancheck();

} // namespace blasius::lapacke_adapter

#endif // BLASIUS_LAPACKE_ADAPTER_LAPACKE_ADAPTER_HPP

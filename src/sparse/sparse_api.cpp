// SPDX-License-Identifier: Apache-2.0
/**
 * @file sparse_api.cpp
 * @brief The public sparse C API (blasius/blasius_sparse.h) over the sparse
 *        Slots.
 *
 * Each matrix handle binds to the provider that was Active when it was created
 * and keeps it until destroyed, so a Swap never changes how an existing matrix
 * is computed. An operation that provider lacks runs on the Baseline provider,
 * from the same borrowed arrays (runOperation()), unless `on_missing` or
 * `sparse.on_missing` refuses that; the same choice covers a matrix a provider
 * declines and a named provider that can't be used (create()). Errors from the Adapters map to ::blasius_sparse_status here,
 * and every call that can throw runs inside guarded(), so that no exception
 * crosses the C ABI (ADR 0005).
 */
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

#include "blasius/blasius_sparse.h"
#include "c_enum.hpp"
#include "conversion.hpp"
#include "logging.hpp"
#include "sparse_adapter.hpp"
#include "sparse_products.hpp"
#include "sparse_slots.hpp"

using namespace blasius;
namespace sp = blasius::sparse;

namespace {

/** @brief A matrix as one provider holds it. */
struct ProviderMatrix {
    const sp::ProviderEntry* provider{nullptr}; /**< the provider; never null once the matrix exists */
    void* handle{nullptr};                      /**< what its Adapter keeps for the matrix; may be null */
};

} // namespace

/**
 * @brief Opaque handle: the view of the caller's arrays plus the provider bound at creation.
 *
 * The entry is retained by the sparse Slots for the life of the process, so a Swap away from it
 * never leaves a matrix dangling. The C API declares it incomplete as `blasius::abi::sparse_mat_s`
 * (abi/sparse.hpp; `struct blasius_sparse_mat_s` in C). The operations take it const, and the
 * mutable members are what they keep: one thread at a time uses a handle.
 */
struct blasius::abi::sparse_mat_s {
    sp::MatrixView view{};
    ProviderMatrix bound{};
    mutable std::optional<ProviderMatrix> baseline;     /**< the matrix at the Baseline provider; built at the first Gap */
    mutable const sp::ProviderEntry* last_run{nullptr}; /**< the provider of the last operation that succeeded */
    mutable std::optional<bool> singular;               /**< isSingular() of the values now, once a solve has asked */
    unsigned long long values_version{0};               /**< how often the values have changed */
};

namespace {

/** @brief The operations a provider may lack; the values are the bits of ProviderEntry::gaps_logged. */
enum class Operation : std::uint8_t { spmv, spmm, trsv, trsm, convert, spgemm, add };

/** @brief A plan's operand, and the values it had when the plan was made. */
struct PlanOperand {
    const blasius_sparse_mat* mat{nullptr};
    sp::Op op{sp::Op::no_trans};
    unsigned long long values_version{0};

    /** @brief Whether the values have changed since. */
    [[nodiscard]] bool outdated() const { return mat != nullptr && values_version != mat->values_version; }
};

} // namespace

/**
 * @brief Opaque handle: a new matrix, computed and not yet written out.
 *
 * It keeps its lines so that writing them can't fail, and makes them again when an operand's values
 * are newer.
 */
struct blasius::abi::sparse_plan_s {
    Operation operation{Operation::convert};
    PlanOperand a{};
    PlanOperand b{};                               /**< spgemm and add only */
    alignas(16) std::array<std::byte, 16> alpha{}; /**< add only: the scale of op(A), of A's datatype */
    sp::Format format{sp::Format::csr};
    sp::BlockShape block{}; /**< BSR only */
    sp::Lines lines{};
    std::optional<std::int64_t> nnz; /**< what the caller was told, once it was */
};

namespace {

/** @brief The C API's status for an internal Status: bad arguments, unsupported, or a provider failure. */
blasius_sparse_status toCStatus(Status s) {
    switch (s) {
        case Status::Ok: return BLASIUS_SPARSE_OK;
        case Status::InvalidConfig: return BLASIUS_SPARSE_INVALID_ARG;
        case Status::Unsupported:
        case Status::NoProvider: return BLASIUS_SPARSE_UNSUPPORTED;
        default: return BLASIUS_SPARSE_PROVIDER_FAILURE;
    }
}

/**
 * @brief Run `f` (returning blasius_sparse_status) so that no exception leaves: running out of
 *        memory becomes ::BLASIUS_SPARSE_ALLOC_FAILED, anything else ::BLASIUS_SPARSE_PROVIDER_FAILURE.
 */
template <class F>
[[nodiscard]] blasius_sparse_status guarded(F&& f) noexcept {
    try {
        return f();
    } catch (const std::bad_alloc&) { return BLASIUS_SPARSE_ALLOC_FAILED; } catch (...) {
        return BLASIUS_SPARSE_PROVIDER_FAILURE;
    }
}

/** @brief Whether the caller's int @p v is one of the members @p members. */
template <class... E>
[[nodiscard]] constexpr bool isOneOf(int v, E... members) noexcept {
    return ((v == static_cast<int>(members)) || ...);
}

/** @brief Whether the caller's `op` names an operation; any other int is refused, never run as no-transpose. */
[[nodiscard]] bool isMember(const blasius_sparse_op& op) noexcept {
    return isOneOf(c_value(op), sp::Op::no_trans, sp::Op::trans, sp::Op::conj_trans);
}

/** @brief Whether the caller's `format` is a member. */
[[nodiscard]] bool isMember(const blasius_sparse_format& format) noexcept {
    return isOneOf(c_value(format), sp::Format::csr, sp::Format::csc, sp::Format::coo, sp::Format::bsr);
}

/** @brief Whether the caller's `layout` is a member. */
[[nodiscard]] bool isMember(const blasius_sparse_layout& layout) noexcept {
    return isOneOf(c_value(layout), sp::Layout::row_major, sp::Layout::col_major);
}

/** @brief The descriptor of a CSR matrix as the typed create functions take it. */
[[nodiscard]] blasius_sparse_desc csrDesc(blasius_sparse_dtype dtype, blasius_width width, std::int64_t rows, std::int64_t cols,
                                          std::int64_t nnz, const void* row_ptr, const void* col_ind, const void* values) {
    blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
    d.dtype = dtype;
    d.offset_width = width;
    d.index_width = width;
    d.rows = rows;
    d.cols = cols;
    d.nnz = nnz;
    d.offsets = row_ptr;
    d.indices = col_ind;
    d.values = values;
    return d;
}

/** @brief Whether blocks of this shape divide a matrix of @p rows rows and @p cols columns. */
[[nodiscard]] bool isBlockShape(int block_rows, int block_cols, const blasius_sparse_layout& layout, std::int64_t rows, std::int64_t cols) {
    return block_rows >= 1 && block_cols >= 1 && isMember(layout) && rows % block_rows == 0 && cols % block_cols == 0;
}

/**
 * @brief Whether a descriptor is valid.
 * @return ::BLASIUS_SPARSE_OK or ::BLASIUS_SPARSE_INVALID_ARG.
 */
[[nodiscard]] blasius_sparse_status checkDesc(const blasius_sparse_desc& d) {
    using abi::sparse_diag;
    using abi::sparse_dtype;
    using abi::sparse_fill;
    using abi::sparse_format;
    using abi::sparse_kind;
    const int format = c_value(d.format);
    const int dtype = c_value(d.dtype);
    const int offsets = c_value(d.offset_width);
    const int indices = c_value(d.index_width);
    const int kind = c_value(d.kind);
    if (!isMember(d.format) || !isOneOf(dtype, sparse_dtype::s, sparse_dtype::d, sparse_dtype::c, sparse_dtype::z) ||
        !isOneOf(offsets, abi::width::lp64, abi::width::ilp64) || !isOneOf(indices, abi::width::lp64, abi::width::ilp64) ||
        !isOneOf(d.index_base, 0, 1) ||
        !isOneOf(kind, sparse_kind::general, sparse_kind::symmetric, sparse_kind::hermitian, sparse_kind::triangular) ||
        !isOneOf(c_value(d.fill), sparse_fill::none, sparse_fill::lower, sparse_fill::upper) ||
        !isOneOf(c_value(d.diag), sparse_diag::non_unit, sparse_diag::unit)) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }

    const bool ilp64 = isOneOf(offsets, abi::width::ilp64);
    if (!ilp64 && isOneOf(indices, abi::width::ilp64)) { return BLASIUS_SPARSE_INVALID_ARG; }
    if (d.rows < 0 || d.cols < 0 || d.nnz < 0) { return BLASIUS_SPARSE_INVALID_ARG; }
    if (!ilp64 && (!std::in_range<int>(d.rows) || !std::in_range<int>(d.cols) || !std::in_range<int>(d.nnz))) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }

    const bool bsr = isOneOf(format, sparse_format::bsr);
    if (bsr ? !isBlockShape(d.block_rows, d.block_cols, d.block_layout, d.rows, d.cols)
            : d.block_rows != 0 || d.block_cols != 0 || c_value(d.block_layout) != 0) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }

    // 32-bit indices can't count a larger dimension, whatever the offsets are; BSR's count blocks.
    const bool csc = isOneOf(format, sparse_format::csc);
    const std::int64_t counted = csc ? d.rows : d.cols / (bsr ? d.block_cols : 1);
    if (isOneOf(indices, abi::width::lp64) && !std::in_range<int>(counted)) { return BLASIUS_SPARSE_INVALID_ARG; }

    // Exactly a matrix that is not general has a triangle, and it is square.
    const bool general = isOneOf(kind, sparse_kind::general);
    if (general != isOneOf(c_value(d.fill), sparse_fill::none)) { return BLASIUS_SPARSE_INVALID_ARG; }
    if (general ? c_value(d.diag) != 0 : d.rows != d.cols) { return BLASIUS_SPARSE_INVALID_ARG; }
    const bool no_offsets = isOneOf(format, sparse_format::coo) && d.nnz == 0; // COO has an offset per entry
    if ((d.offsets == nullptr && !no_offsets) || (d.nnz > 0 && (d.indices == nullptr || d.values == nullptr))) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }
    return BLASIUS_SPARSE_OK;
}

/** @brief The internal name of a checked width. */
[[nodiscard]] config::IndexWidth indexWidth(blasius_width width) {
    return width == abi::width::ilp64 ? config::IndexWidth::ILP64 : config::IndexWidth::LP64;
}

/** @brief "lp64" or "ilp64", for a message. */
const char* widthName(config::IndexWidth width) { return width == config::IndexWidth::ILP64 ? "ilp64" : "lp64"; }

/** @brief What `abort` does with something no provider may serve: log @p parts at Error, deliver what is held back, abort. */
template <class... Parts>
[[noreturn]] void abortCall(const LogFields& fields, const Parts&... parts) {
    log(LogLevel::Error, fields, parts...);
    flushLogsBeforeAbort();
    std::abort();
}

/**
 * @brief End a create for which no provider can be used: `sparse.on_missing` (or `on_missing`)
 *        refused the fallback.
 * @return ::BLASIUS_SPARSE_UNSUPPORTED; does not return under `abort`.
 */
blasius_sparse_status refuseWithoutProvider(sp::SparseSlots& slots, config::IndexWidth width) {
    if (slots.onMissing() == config::sparse_on_missing::abort) {
        abortCall({.event = BLASIUS_LOG_EVENT_NO_PROVIDER, .slot = sparseSlot(width == config::IndexWidth::ILP64)},
                  "cannot create a sparse matrix (", widthName(width), "): ", slots.whyNoProvider(width), " and ", slots.onMissingText());
    }
    return BLASIUS_SPARSE_UNSUPPORTED; // the Slot logged why, once
}

/**
 * @brief End a create whose matrix @p active declined, for @p why, where the Baseline provider may
 *        not take it.
 * @return ::BLASIUS_SPARSE_UNSUPPORTED; does not return under `abort`.
 */
blasius_sparse_status refuseDeclined(sp::SparseSlots& slots, const sp::ProviderEntry& active, Status why) {
    const auto baseline = slots.baselineName(active.width);
    const LogFields fields{
        .event = BLASIUS_LOG_EVENT_SPARSE_DECLINED,
        .slot = sparseSlot(active.width == config::IndexWidth::ILP64),
        .provider = active.name,
        .baseline = baseline,
    };
    if (slots.onMissing() == config::sparse_on_missing::abort) {
        abortCall(fields, "cannot create a sparse matrix (", widthName(active.width), "): the provider '", active.name, "' declined it (",
                  to_string(why), ") and ", slots.onMissingText(), ", so the baseline provider '", baseline, "' is not consulted");
    }
    log(LogLevel::Info, fields, "sparse provider '", active.name, "' declined matrix (", to_string(why), "); not created, because ",
        slots.onMissingText());
    return BLASIUS_SPARSE_UNSUPPORTED;
}

/**
 * @brief The matrix at the sparse Baseline provider of its Slot, or at the reference provider when
 *        that declines it too.
 */
ProviderMatrix atBaseline(const sp::MatrixView& view) {
    auto& slots = sp::SparseSlots::instance();
    ProviderMatrix m{.provider = &slots.baseline(view.width), .handle = nullptr};
    // A configured Baseline provider may decline the matrix; the reference provider takes every one.
    if (auto st = m.provider->adapter->createHandle(view, &m.handle); !ok(st)) {
        log(LogLevel::Info,
            {
                .event = BLASIUS_LOG_EVENT_SPARSE_DECLINED,
                .slot = sparseSlot(view.width == config::IndexWidth::ILP64),
                .baseline = m.provider->name,
            },
            "sparse baseline provider '", m.provider->name, "' declined matrix (", to_string(st), "); using reference provider");
        m = {.provider = &slots.reference(view.width), .handle = nullptr};
    }
    return m;
}

/**
 * @brief Validate the descriptor, then bind a new matrix to the Active provider.
 *
 * The matrix keeps the provider that was Active at this moment for its whole
 * life. When that provider declines it, the matrix moves to the sparse Baseline
 * provider, and to the reference provider if that declines it too, unless
 * SparseSlots::onMissing() refuses that.
 * May throw; @p mat is then null and nothing is leaked.
 * @param[out] mat Receives the new matrix, or null on failure.
 * @param desc     The matrix.
 * @return ::BLASIUS_SPARSE_OK, or why no matrix was created.
 */
blasius_sparse_status create(blasius_sparse_mat** mat, const blasius_sparse_desc* desc) {
    if (mat == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    *mat = nullptr;
    if (desc == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    if (const auto st = checkDesc(*desc); st != BLASIUS_SPARSE_OK) { return st; }

    const auto width = indexWidth(desc->offset_width);
    auto handle = std::make_unique<blasius_sparse_mat>();
    handle->view = sp::MatrixView{
        .rows = desc->rows,
        .cols = desc->cols,
        .nnz = desc->nnz,
        .offsets = desc->offsets,
        .indices = desc->indices,
        .values = desc->values,
        .dtype = desc->dtype,
        .width = width,
        .index_width = indexWidth(desc->index_width),
        .format = desc->format,
        .base = desc->index_base,
        .kind = desc->kind,
        .fill = desc->fill,
        .diag = desc->diag,
    };
    // Blocks of one entry are entries: the same arrays are a CSR matrix, which every provider takes.
    if (desc->format == sp::Format::bsr && (desc->block_rows != 1 || desc->block_cols != 1)) {
        handle->view.block_rows = desc->block_rows;
        handle->view.block_cols = desc->block_cols;
        handle->view.block_layout = desc->block_layout;
    } else if (desc->format == sp::Format::bsr) {
        handle->view.format = sp::Format::csr;
    }

    // Bind the Slot's Active provider as of now; it stays bound until the
    // matrix is destroyed, whatever later Swaps do. When it declines the
    // matrix (unsupported width, load/inspection failure) the matrix moves to
    // the sparse Baseline provider, visible through the per-matrix query.
    auto& slots = sp::SparseSlots::instance();
    handle->bound.provider = slots.active(width);
    if (handle->bound.provider == nullptr) { return refuseWithoutProvider(slots, width); }
    if (auto st = handle->bound.provider->adapter->createHandle(handle->view, &handle->bound.handle); !ok(st)) {
        if (slots.onMissing() != config::sparse_on_missing::baseline) { return refuseDeclined(slots, *handle->bound.provider, st); }
        const auto& active = handle->bound.provider->name;
        const auto& baseline = slots.baseline(width).name;
        log(LogLevel::Info,
            {
                .event = BLASIUS_LOG_EVENT_SPARSE_DECLINED,
                .slot = sparseSlot(width == config::IndexWidth::ILP64),
                .provider = active,
                .baseline = baseline,
            },
            "sparse provider '", active, "' declined matrix (", to_string(st), "); using baseline provider '", baseline, "'");
        handle->bound = atBaseline(handle->view);
    }
    *mat = handle.release();
    return BLASIUS_SPARSE_OK;
}

/** @brief Drop what the Baseline provider holds for @p mat; the next Gap builds it again. */
void dropBaseline(const blasius_sparse_mat& mat) {
    if (const auto held = std::exchange(mat.baseline, std::nullopt)) { held->provider->adapter->destroyHandle(held->handle); }
}

/** @brief An operation's name in the log. */
constexpr const char* nameOf(Operation operation) {
    switch (operation) {
        case Operation::spmv: return "spmv";
        case Operation::spmm: return "spmm";
        case Operation::trsv: return "trsv";
        case Operation::trsm: return "trsm";
        case Operation::spgemm: return "spgemm";
        case Operation::add: return "add";
        case Operation::convert: break;
    }
    return "convert";
}

/** @brief Whether this is the first time bit @p bit of @p entry's logged Gaps is asked for. */
bool firstGap(const sp::ProviderEntry& entry, unsigned bit) {
    const std::uint32_t mask = 1U << bit;
    return (entry.gaps_logged.fetch_or(mask, std::memory_order_relaxed) & mask) == 0;
}

/**
 * @brief End an operation @p lacking can't serve, where the Baseline provider may not serve it.
 * @return ::BLASIUS_SPARSE_UNSUPPORTED, logged at Info once per operation, provider and width; does
 *         not return under `abort`.
 */
blasius_sparse_status refuseGap(sp::SparseSlots& slots, Operation operation, const sp::ProviderEntry& lacking) {
    const char* const name = nameOf(operation);
    const bool aborts = slots.onMissing() == config::sparse_on_missing::abort;
    constexpr unsigned kRefused = 16; // the served Gaps' bits lie below
    if (!aborts && !firstGap(lacking, kRefused + static_cast<unsigned>(operation))) { return BLASIUS_SPARSE_UNSUPPORTED; }
    const auto baseline = slots.baselineName(lacking.width);
    const LogFields fields{
        .event = BLASIUS_LOG_EVENT_UNSERVED,
        .slot = sparseSlot(lacking.width == config::IndexWidth::ILP64),
        .routine = name,
        .provider = lacking.name,
        .baseline = baseline,
    };
    if (aborts) {
        abortCall(fields, "cannot run sparse ", name, " (", widthName(lacking.width), "): the matrix's provider '", lacking.name,
                  "' cannot serve it and ", slots.onMissingText(), ", so the baseline provider '", baseline, "' is not consulted");
    }
    log(LogLevel::Info, fields, "sparse provider '", lacking.name, "' cannot serve this ", name, "; the call returns unsupported, because ",
        slots.onMissingText(), " (logged once per operation)");
    return BLASIUS_SPARSE_UNSUPPORTED;
}

/** @brief Warn, once per operation, provider and width, that @p baseline serves an operation @p lacking does not (ADR 0008). */
void logGap(Operation operation, const sp::ProviderEntry& lacking, const sp::ProviderEntry& baseline) {
    if (!firstGap(lacking, static_cast<unsigned>(operation))) { return; }
    const char* const name = nameOf(operation);
    log(LogLevel::Warning,
        {
            .event = BLASIUS_LOG_EVENT_GAP_ROUTED,
            .slot = sparseSlot(lacking.width == config::IndexWidth::ILP64),
            .routine = name,
            .provider = lacking.name,
            .baseline = baseline.name,
        },
        "sparse provider '", lacking.name, "' cannot serve this ", name, "; the baseline provider '", baseline.name,
        "' serves it (logged once per operation)");
}

/**
 * @brief Run one operation on the matrix's provider, or, where that is a Gap, on the Baseline
 *        provider and then the reference provider, always whole and from the borrowed arrays.
 *        Where SparseSlots::onMissing() refuses that, abort or return ::BLASIUS_SPARSE_UNSUPPORTED.
 *
 * The matrix stays bound to its provider: the next call asks it again.
 * @param mat       The matrix.
 * @param operation The operation, for the log.
 * @param run       `Status(Adapter&, void* handle)`; Status::Unsupported means a Gap and an untouched output.
 */
template <class F>
blasius_sparse_status runOperation(const blasius_sparse_mat& mat, Operation operation, F&& run) {
    const auto* by = mat.bound.provider;
    auto st = run(*by->adapter, mat.bound.handle);
    if (st == Status::Unsupported) {
        auto& slots = sp::SparseSlots::instance();
        if (slots.onMissing() != config::sparse_on_missing::baseline) { return refuseGap(slots, operation, *by); }
        if (!mat.baseline) { mat.baseline = atBaseline(mat.view); }
        by = mat.baseline->provider;
        if (by != mat.bound.provider) { st = run(*by->adapter, mat.baseline->handle); }
        if (st == Status::Unsupported) {
            by = &slots.reference(mat.view.width);
            st = run(*by->adapter, nullptr);
        }
        if (ok(st)) { logGap(operation, *mat.bound.provider, *by); }
    }
    if (ok(st)) { mat.last_run = by; }
    return toCStatus(st);
}

/**
 * @brief The typed create functions' common body: CSR arrays of one index width, which @p Index
 *        states (`int` or the 64-bit `std::int64_t`, the public header's default blasius_int64).
 */
template <class Index>
blasius_sparse_status createCsr(blasius_sparse_dtype dtype, blasius_sparse_mat** mat, Index rows, Index cols, Index nnz,
                                const Index* row_ptr, const Index* col_ind, const void* values) {
    const auto width = std::is_same_v<Index, int> ? BLASIUS_WIDTH_LP64 : BLASIUS_WIDTH_ILP64;
    const auto desc = csrDesc(dtype, width, rows, cols, nnz, row_ptr, col_ind, values);
    return guarded([&] { return create(mat, &desc); });
}

/** @brief The spmv functions' common body: every pointer is to @p dtype, which must be the matrix's. */
blasius_sparse_status spmv(sp::Dtype dtype, blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat, const void* x,
                           const void* beta, void* y) {
    if (!isMember(op) || (alpha == nullptr) || (mat == nullptr) || (x == nullptr) || (beta == nullptr) || (y == nullptr)) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }
    if (mat->view.dtype != dtype) { return BLASIUS_SPARSE_TYPE_MISMATCH; }
    return guarded([&] {
        return runOperation(*mat, Operation::spmv,
                            [&](sp::Adapter& adapter, void* handle) { return adapter.spmv(op, alpha, mat->view, handle, x, beta, y); });
    });
}

/** @brief The spmm functions' common body: every pointer is to @p dtype, which must be the matrix's. */
blasius_sparse_status spmm(sp::Dtype dtype, blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                           const blasius_sparse_mat* mat, const void* b, std::int64_t ncols_b, std::int64_t ldb, const void* beta, void* c,
                           std::int64_t ldc) {
    if (!isMember(layout) || !isMember(op) || (alpha == nullptr) || (mat == nullptr) || (b == nullptr) || (beta == nullptr) ||
        (c == nullptr) || ncols_b < 0) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }
    const bool trans = op != sp::Op::no_trans;
    const bool by_rows = layout == sp::Layout::row_major;
    const std::int64_t rows_b = trans ? mat->view.rows : mat->view.cols;
    const std::int64_t rows_c = trans ? mat->view.cols : mat->view.rows;
    const std::int64_t min_ldb = by_rows ? ncols_b : rows_b;
    const std::int64_t min_ldc = by_rows ? ncols_b : rows_c;
    if (ldb < min_ldb || ldc < min_ldc) { return BLASIUS_SPARSE_INVALID_ARG; }
    if (mat->view.dtype != dtype) { return BLASIUS_SPARSE_TYPE_MISMATCH; }
    return guarded([&] {
        return runOperation(*mat, Operation::spmm, [&](sp::Adapter& adapter, void* handle) {
            return adapter.spmm(layout, op, alpha, mat->view, handle, b, ncols_b, ldb, beta, c, ldc);
        });
    });
}

/** @brief Whether a solve with @p mat can run: triangular, of @p dtype, and with no zero on its diagonal. */
blasius_sparse_status checkSolve(const blasius_sparse_mat& mat, sp::Dtype dtype) {
    if (mat.view.kind != sp::Kind::triangular) { return BLASIUS_SPARSE_INVALID_ARG; }
    if (mat.view.dtype != dtype) { return BLASIUS_SPARSE_TYPE_MISMATCH; }
    if (!mat.singular) { mat.singular = sp::isSingular(mat.view); }
    return *mat.singular ? BLASIUS_SPARSE_SINGULAR : BLASIUS_SPARSE_OK;
}

/** @brief The trsv functions' common body: every pointer is to @p dtype, which must be the matrix's. */
blasius_sparse_status trsv(sp::Dtype dtype, blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat, const void* b,
                           void* x) {
    if (!isMember(op) || (alpha == nullptr) || (mat == nullptr) || (b == nullptr) || (x == nullptr)) { return BLASIUS_SPARSE_INVALID_ARG; }
    return guarded([&] {
        if (const auto st = checkSolve(*mat, dtype); st != BLASIUS_SPARSE_OK) { return st; }
        return runOperation(*mat, Operation::trsv,
                            [&](sp::Adapter& adapter, void* handle) { return adapter.trsv(op, alpha, mat->view, handle, b, x); });
    });
}

/** @brief The trsm functions' common body: every pointer is to @p dtype, which must be the matrix's. */
blasius_sparse_status trsm(sp::Dtype dtype, blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                           const blasius_sparse_mat* mat, const void* b, std::int64_t ncols, std::int64_t ldb, void* x, std::int64_t ldx) {
    if (!isMember(layout) || !isMember(op) || (alpha == nullptr) || (mat == nullptr) || (b == nullptr) || (x == nullptr) || ncols < 0) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }
    const std::int64_t min_ld = layout == sp::Layout::row_major ? ncols : mat->view.rows;
    if (ldb < min_ld || ldx < min_ld) { return BLASIUS_SPARSE_INVALID_ARG; }
    return guarded([&] {
        if (const auto st = checkSolve(*mat, dtype); st != BLASIUS_SPARSE_OK) { return st; }
        return runOperation(*mat, Operation::trsm, [&](sp::Adapter& adapter, void* handle) {
            return adapter.trsm(layout, op, alpha, mat->view, handle, b, ncols, ldb, x, ldx);
        });
    });
}

/**
 * @brief The second operand of an operation, as the provider that runs it takes it: with the handle it
 *        already has there, else with one for this call, over the same arrays.
 */
class SecondOperand {
  public:
    SecondOperand(const blasius_sparse_mat& mat, sp::Adapter& at) : at_(at), operand_{.mat = mat.view, .handle = nullptr} {
        if (mat.bound.provider->adapter == &at) {
            operand_.handle = mat.bound.handle;
        } else if (mat.baseline && mat.baseline->provider->adapter == &at) {
            operand_.handle = mat.baseline->handle;
        } else {
            taken_ = ok(at.createHandle(mat.view, &made_));
            operand_.handle = made_;
        }
    }
    ~SecondOperand() { at_.destroyHandle(made_); }
    SecondOperand(const SecondOperand&) = delete;
    SecondOperand(SecondOperand&&) = delete;
    SecondOperand& operator=(const SecondOperand&) = delete;
    SecondOperand& operator=(SecondOperand&&) = delete;

    /** @brief Whether the provider takes the matrix; if not, the operation is a Gap. */
    [[nodiscard]] bool taken() const { return taken_; }
    /** @brief The matrix and its handle there. */
    [[nodiscard]] const sp::Operand& operand() const { return operand_; }

  private:
    sp::Adapter& at_;
    sp::Operand operand_;
    void* made_{nullptr};
    bool taken_{true};
};

/**
 * @brief Whether 32-bit offsets can't count the entries of @p plan's result. Asked before any provider,
 *        so that no library has to notice.
 */
bool overflows(const blasius_sparse_plan& plan) {
    const auto& a = plan.a.mat->view;
    if (a.width != config::IndexWidth::LP64) { return false; } // memory runs out first
    constexpr long long kMost = std::numeric_limits<int>::max();
    switch (plan.operation) {
        case Operation::spgemm: return sp::productExceeds(plan.a.op, a, plan.b.op, plan.b.mat->view, kMost);
        case Operation::add: return sp::sumExceeds(plan.a.op, a, plan.b.mat->view, kMost);
        default: return plan.format != sp::Format::bsr && sp::storedExceeds(a, kMost); // there are no more blocks than entries
    }
}

/**
 * @brief Make @p plan's lines from the matrices as they are now; on failure the plan is as it was.
 * @return ::BLASIUS_SPARSE_OK, or why there are none.
 */
blasius_sparse_status makeLines(blasius_sparse_plan& plan) {
    const auto& a = *plan.a.mat;
    sp::Lines lines;
    const auto keep = [&](const sp::MatrixView& made) {
        // A conversion keeps the attributes, and the lines of BSR start as its rows; a product or a sum is general.
        const bool converts = plan.operation == Operation::convert;
        lines = sp::orderedLines(made, plan.format == sp::Format::bsr ? sp::Format::csr : plan.format,
                                 converts ? plan.a.op : sp::Op::no_trans, converts ? a.view : made);
    };
    const auto st = runOperation(a, plan.operation, [&](sp::Adapter& adapter, void* handle) {
        if (plan.operation == Operation::convert) { return adapter.toCsr(sp::rowsOperation(plan.format, plan.a.op), a.view, handle, keep); }
        const SecondOperand b(*plan.b.mat, adapter);
        if (!b.taken()) { return Status::Unsupported; }
        const sp::Operand first{.mat = a.view, .handle = handle};
        if (plan.operation == Operation::add) { return adapter.add(plan.a.op, plan.alpha.data(), first, b.operand(), keep); }
        return adapter.spgemm(plan.a.op, first, plan.b.op, b.operand(), keep);
    });
    if (st != BLASIUS_SPARSE_OK) { return st; }
    if (plan.format == sp::Format::bsr) {
        lines = sp::inBlocks(lines, plan.a.op == sp::Op::no_trans ? a.view.cols : a.view.rows, a.view.dtype, plan.block);
    }
    // The caller's arrays have the size it was told. The structure can't change, unless a provider makes it from the values.
    if (plan.nnz && lines.nnz() != *plan.nnz) { return BLASIUS_SPARSE_PROVIDER_FAILURE; }
    plan.lines = std::move(lines);
    plan.a.values_version = a.values_version;
    if (plan.b.mat != nullptr) {
        plan.b.mat->last_run = a.last_run;
        plan.b.values_version = plan.b.mat->values_version;
    }
    return BLASIUS_SPARSE_OK;
}

/** @brief The common end of the plan functions, whose arguments are checked: make the plan and count its entries. */
blasius_sparse_status finishPlan(blasius_sparse_plan** plan, std::unique_ptr<blasius_sparse_plan> made, std::int64_t* nnz) {
    if (overflows(*made)) { return BLASIUS_SPARSE_OVERFLOW; }
    if (const auto st = makeLines(*made); st != BLASIUS_SPARSE_OK) { return st; }
    made->nnz = made->lines.nnz();
    *nnz = *made->nnz;
    *plan = made.release();
    return BLASIUS_SPARSE_OK;
}

/** @brief Whether @p mat's index type can count @p size columns, or rows, of a result. */
bool canCount(const blasius_sparse_mat& mat, std::int64_t size) {
    return mat.view.index_width == config::IndexWidth::ILP64 || std::in_range<int>(size);
}

/** @brief The rows of op(@p mat). */
std::int64_t rowsOf(blasius_sparse_op op, const blasius_sparse_mat& mat) { return op == sp::Op::no_trans ? mat.view.rows : mat.view.cols; }
/** @brief The columns of op(@p mat). */
std::int64_t colsOf(blasius_sparse_op op, const blasius_sparse_mat& mat) { return op == sp::Op::no_trans ? mat.view.cols : mat.view.rows; }

/** @brief Whether two operands have one datatype and the same index types. */
bool sameTypes(const sp::MatrixView& a, const sp::MatrixView& b) {
    return a.dtype == b.dtype && a.width == b.width && a.index_width == b.index_width;
}

/** @brief The add_plan functions' common body: @p alpha is to @p dtype, which must be the matrices'. */
blasius_sparse_status addPlan(sp::Dtype dtype, blasius_sparse_plan** plan, blasius_sparse_op op, const void* alpha,
                              const blasius_sparse_mat* a, const blasius_sparse_mat* b, std::int64_t* nnz) {
    if (plan == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    *plan = nullptr;
    if (!isMember(op) || alpha == nullptr || a == nullptr || b == nullptr || nnz == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    if (a->view.dtype != dtype || !sameTypes(a->view, b->view)) { return BLASIUS_SPARSE_TYPE_MISMATCH; }
    if (rowsOf(op, *a) != b->view.rows || colsOf(op, *a) != b->view.cols || !canCount(*b, b->view.cols)) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }
    return guarded([&] {
        auto made = std::make_unique<blasius_sparse_plan>();
        made->operation = Operation::add;
        made->a = {.mat = a, .op = op};
        made->b = {.mat = b};
        sp::withValueType(dtype, [&]<class T>(std::type_identity<T> /*type*/) { std::memcpy(made->alpha.data(), alpha, sizeof(T)); });
        return finishPlan(plan, std::move(made), nnz);
    });
}

} // namespace

extern "C" {

const char* blasius_sparse_status_string(blasius_sparse_status status) {
    switch (blasius::c_value(status)) { // the caller's int, never an out-of-range enum
        case BLASIUS_SPARSE_OK: return "ok";
        case BLASIUS_SPARSE_INVALID_ARG: return "invalid argument";
        case BLASIUS_SPARSE_UNSUPPORTED: return "unsupported";
        case BLASIUS_SPARSE_PROVIDER_FAILURE: return "provider failure";
        case BLASIUS_SPARSE_ALLOC_FAILED: return "out of memory";
        case BLASIUS_SPARSE_TYPE_MISMATCH: return "type mismatch";
        case BLASIUS_SPARSE_SINGULAR: return "singular matrix";
        case BLASIUS_SPARSE_OVERFLOW: return "too many entries for the offsets";
        default: return "unknown status";
    }
}

const char* blasius_sparse_provider_name(blasius_width width) {
    const int wv = blasius::c_value(width);                                        // the caller's int
    if (wv != BLASIUS_WIDTH_LP64 && wv != BLASIUS_WIDTH_ILP64) { return nullptr; } // not a width: no name, not LP64's
    const auto w = wv == BLASIUS_WIDTH_ILP64 ? config::IndexWidth::ILP64 : config::IndexWidth::LP64;
    try {
        const auto* active = sp::SparseSlots::instance().active(w); // the first use of the Slot selects its provider
        return active != nullptr ? active->name.c_str() : nullptr;
    } catch (...) { return nullptr; }
}

const char* blasius_sparse_matrix_provider_name(const blasius_sparse_mat* mat) {
    return mat != nullptr ? mat->bound.provider->name.c_str() : nullptr;
}

const char* blasius_sparse_matrix_last_provider_name(const blasius_sparse_mat* mat) {
    return mat != nullptr && mat->last_run != nullptr ? mat->last_run->name.c_str() : nullptr;
}

blasius_sparse_status blasius_sparse_create(blasius_sparse_mat** mat, const blasius_sparse_desc* desc) {
    return guarded([&] { return create(mat, desc); });
}

blasius_sparse_status blasius_sparse_create_csr_s(blasius_sparse_mat** mat, int rows, int cols, int nnz, const int* row_ptr,
                                                  const int* col_ind, const float* values) {
    return createCsr(BLASIUS_SPARSE_DTYPE_S, mat, rows, cols, nnz, row_ptr, col_ind, values);
}

blasius_sparse_status blasius_sparse_create_csr_s_64(blasius_sparse_mat** mat, std::int64_t rows, std::int64_t cols, std::int64_t nnz,
                                                     const std::int64_t* row_ptr, const std::int64_t* col_ind, const float* values) {
    return createCsr(BLASIUS_SPARSE_DTYPE_S, mat, rows, cols, nnz, row_ptr, col_ind, values);
}

blasius_sparse_status blasius_sparse_create_csr_d(blasius_sparse_mat** mat, int rows, int cols, int nnz, const int* row_ptr,
                                                  const int* col_ind, const double* values) {
    return createCsr(BLASIUS_SPARSE_DTYPE_D, mat, rows, cols, nnz, row_ptr, col_ind, values);
}

blasius_sparse_status blasius_sparse_create_csr_d_64(blasius_sparse_mat** mat, std::int64_t rows, std::int64_t cols, std::int64_t nnz,
                                                     const std::int64_t* row_ptr, const std::int64_t* col_ind, const double* values) {
    return createCsr(BLASIUS_SPARSE_DTYPE_D, mat, rows, cols, nnz, row_ptr, col_ind, values);
}

blasius_sparse_status blasius_sparse_create_csr_c(blasius_sparse_mat** mat, int rows, int cols, int nnz, const int* row_ptr,
                                                  const int* col_ind, const void* values) {
    return createCsr(BLASIUS_SPARSE_DTYPE_C, mat, rows, cols, nnz, row_ptr, col_ind, values);
}

blasius_sparse_status blasius_sparse_create_csr_c_64(blasius_sparse_mat** mat, std::int64_t rows, std::int64_t cols, std::int64_t nnz,
                                                     const std::int64_t* row_ptr, const std::int64_t* col_ind, const void* values) {
    return createCsr(BLASIUS_SPARSE_DTYPE_C, mat, rows, cols, nnz, row_ptr, col_ind, values);
}

blasius_sparse_status blasius_sparse_create_csr_z(blasius_sparse_mat** mat, int rows, int cols, int nnz, const int* row_ptr,
                                                  const int* col_ind, const void* values) {
    return createCsr(BLASIUS_SPARSE_DTYPE_Z, mat, rows, cols, nnz, row_ptr, col_ind, values);
}

blasius_sparse_status blasius_sparse_create_csr_z_64(blasius_sparse_mat** mat, std::int64_t rows, std::int64_t cols, std::int64_t nnz,
                                                     const std::int64_t* row_ptr, const std::int64_t* col_ind, const void* values) {
    return createCsr(BLASIUS_SPARSE_DTYPE_Z, mat, rows, cols, nnz, row_ptr, col_ind, values);
}

blasius_sparse_status blasius_sparse_destroy(blasius_sparse_mat* mat) {
    if (mat == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    const std::unique_ptr<blasius_sparse_mat> owned{mat}; // freed whatever the Adapters do
    return guarded([&] {
        dropBaseline(*owned);
        owned->bound.provider->adapter->destroyHandle(owned->bound.handle);
        return BLASIUS_SPARSE_OK;
    });
}

blasius_sparse_status blasius_sparse_values_changed(blasius_sparse_mat* mat) {
    if (mat == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    return guarded([&] {
        dropBaseline(*mat);
        mat->singular.reset();
        ++mat->values_version;
        return toCStatus(mat->bound.provider->adapter->valuesChanged(mat->view, &mat->bound.handle));
    });
}

blasius_sparse_status blasius_sparse_optimize(blasius_sparse_mat* mat, const blasius_sparse_hint* hint) {
    if (mat == nullptr || hint == nullptr || !isMember(hint->op) || hint->expected_calls < 1) { return BLASIUS_SPARSE_INVALID_ARG; }
    switch (c_value(hint->task)) {
        case BLASIUS_SPARSE_TASK_SPMV:
        case BLASIUS_SPARSE_TASK_TRSV: break;
        case BLASIUS_SPARSE_TASK_SPMM:
        case BLASIUS_SPARSE_TASK_TRSM:
            if (!isMember(hint->layout) || hint->ncols < 1) { return BLASIUS_SPARSE_INVALID_ARG; }
            break;
        default: return BLASIUS_SPARSE_INVALID_ARG;
    }
    const bool solve = isOneOf(c_value(hint->task), abi::sparse_task::trsv, abi::sparse_task::trsm);
    if (solve && mat->view.kind != sp::Kind::triangular) { return BLASIUS_SPARSE_INVALID_ARG; }
    return guarded([&] { return toCStatus(mat->bound.provider->adapter->optimize(mat->view, mat->bound.handle, *hint)); });
}

blasius_sparse_status blasius_sparse_spmv_s(blasius_sparse_op op, float alpha, const blasius_sparse_mat* mat, const float* x, float beta,
                                            float* y) {
    return spmv(sp::Dtype::s, op, &alpha, mat, x, &beta, y);
}

blasius_sparse_status blasius_sparse_spmv_d(blasius_sparse_op op, double alpha, const blasius_sparse_mat* mat, const double* x, double beta,
                                            double* y) {
    return spmv(sp::Dtype::d, op, &alpha, mat, x, &beta, y);
}

blasius_sparse_status blasius_sparse_spmv_c(blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat, const void* x,
                                            const void* beta, void* y) {
    return spmv(sp::Dtype::c, op, alpha, mat, x, beta, y);
}

blasius_sparse_status blasius_sparse_spmv_z(blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat, const void* x,
                                            const void* beta, void* y) {
    return spmv(sp::Dtype::z, op, alpha, mat, x, beta, y);
}

blasius_sparse_status blasius_sparse_spmm_s(blasius_sparse_layout layout, blasius_sparse_op op, float alpha, const blasius_sparse_mat* mat,
                                            const float* b, std::int64_t ncols_b, std::int64_t ldb, float beta, float* c,
                                            std::int64_t ldc) {
    return spmm(sp::Dtype::s, layout, op, &alpha, mat, b, ncols_b, ldb, &beta, c, ldc);
}

blasius_sparse_status blasius_sparse_spmm_d(blasius_sparse_layout layout, blasius_sparse_op op, double alpha, const blasius_sparse_mat* mat,
                                            const double* b, std::int64_t ncols_b, std::int64_t ldb, double beta, double* c,
                                            std::int64_t ldc) {
    return spmm(sp::Dtype::d, layout, op, &alpha, mat, b, ncols_b, ldb, &beta, c, ldc);
}

blasius_sparse_status blasius_sparse_spmm_c(blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                                            const blasius_sparse_mat* mat, const void* b, std::int64_t ncols_b, std::int64_t ldb,
                                            const void* beta, void* c, std::int64_t ldc) {
    return spmm(sp::Dtype::c, layout, op, alpha, mat, b, ncols_b, ldb, beta, c, ldc);
}

blasius_sparse_status blasius_sparse_spmm_z(blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                                            const blasius_sparse_mat* mat, const void* b, std::int64_t ncols_b, std::int64_t ldb,
                                            const void* beta, void* c, std::int64_t ldc) {
    return spmm(sp::Dtype::z, layout, op, alpha, mat, b, ncols_b, ldb, beta, c, ldc);
}

blasius_sparse_status blasius_sparse_trsv_s(blasius_sparse_op op, float alpha, const blasius_sparse_mat* mat, const float* b, float* x) {
    return trsv(sp::Dtype::s, op, &alpha, mat, b, x);
}

blasius_sparse_status blasius_sparse_trsv_d(blasius_sparse_op op, double alpha, const blasius_sparse_mat* mat, const double* b, double* x) {
    return trsv(sp::Dtype::d, op, &alpha, mat, b, x);
}

blasius_sparse_status blasius_sparse_trsv_c(blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat, const void* b,
                                            void* x) {
    return trsv(sp::Dtype::c, op, alpha, mat, b, x);
}

blasius_sparse_status blasius_sparse_trsv_z(blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat, const void* b,
                                            void* x) {
    return trsv(sp::Dtype::z, op, alpha, mat, b, x);
}

blasius_sparse_status blasius_sparse_trsm_s(blasius_sparse_layout layout, blasius_sparse_op op, float alpha, const blasius_sparse_mat* mat,
                                            const float* b, std::int64_t ncols, std::int64_t ldb, float* x, std::int64_t ldx) {
    return trsm(sp::Dtype::s, layout, op, &alpha, mat, b, ncols, ldb, x, ldx);
}

blasius_sparse_status blasius_sparse_trsm_d(blasius_sparse_layout layout, blasius_sparse_op op, double alpha, const blasius_sparse_mat* mat,
                                            const double* b, std::int64_t ncols, std::int64_t ldb, double* x, std::int64_t ldx) {
    return trsm(sp::Dtype::d, layout, op, &alpha, mat, b, ncols, ldb, x, ldx);
}

blasius_sparse_status blasius_sparse_trsm_c(blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                                            const blasius_sparse_mat* mat, const void* b, std::int64_t ncols, std::int64_t ldb, void* x,
                                            std::int64_t ldx) {
    return trsm(sp::Dtype::c, layout, op, alpha, mat, b, ncols, ldb, x, ldx);
}

blasius_sparse_status blasius_sparse_trsm_z(blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                                            const blasius_sparse_mat* mat, const void* b, std::int64_t ncols, std::int64_t ldb, void* x,
                                            std::int64_t ldx) {
    return trsm(sp::Dtype::z, layout, op, alpha, mat, b, ncols, ldb, x, ldx);
}

blasius_sparse_status blasius_sparse_convert_plan(blasius_sparse_plan** plan, blasius_sparse_op op, const blasius_sparse_mat* mat,
                                                  blasius_sparse_format format, std::int64_t* nnz) {
    if (plan == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    *plan = nullptr;
    if (!isMember(op) || mat == nullptr || !isMember(format) || nnz == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    if (format == sp::Format::bsr) { return BLASIUS_SPARSE_INVALID_ARG; } // no block shape
    // The result has the matrix's index type, which may not count the dimension it has to count now.
    if (!canCount(*mat, format == sp::Format::csc ? rowsOf(op, *mat) : colsOf(op, *mat))) { return BLASIUS_SPARSE_INVALID_ARG; }
    return guarded([&] {
        auto made = std::make_unique<blasius_sparse_plan>();
        made->a = {.mat = mat, .op = op};
        made->format = format;
        return finishPlan(plan, std::move(made), nnz);
    });
}

blasius_sparse_status blasius_sparse_convert_bsr_plan(blasius_sparse_plan** plan, blasius_sparse_op op, const blasius_sparse_mat* mat,
                                                      int block_rows, int block_cols, blasius_sparse_layout block_layout,
                                                      std::int64_t* nnz) {
    if (plan == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    *plan = nullptr;
    if (!isMember(op) || mat == nullptr || nnz == nullptr ||
        !isBlockShape(block_rows, block_cols, block_layout, rowsOf(op, *mat), colsOf(op, *mat)) ||
        !canCount(*mat, colsOf(op, *mat) / block_cols)) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }
    return guarded([&] {
        auto made = std::make_unique<blasius_sparse_plan>();
        made->a = {.mat = mat, .op = op};
        made->format = sp::Format::bsr;
        made->block = {.rows = block_rows, .cols = block_cols, .layout = block_layout};
        return finishPlan(plan, std::move(made), nnz);
    });
}

blasius_sparse_status blasius_sparse_spgemm_plan(blasius_sparse_plan** plan, blasius_sparse_op op_a, const blasius_sparse_mat* a,
                                                 blasius_sparse_op op_b, const blasius_sparse_mat* b, std::int64_t* nnz) {
    if (plan == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    *plan = nullptr;
    if (!isMember(op_a) || a == nullptr || !isMember(op_b) || b == nullptr || nnz == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    if (!sameTypes(a->view, b->view)) { return BLASIUS_SPARSE_TYPE_MISMATCH; }
    if (colsOf(op_a, *a) != rowsOf(op_b, *b) || !canCount(*b, colsOf(op_b, *b))) { return BLASIUS_SPARSE_INVALID_ARG; }
    return guarded([&] {
        auto made = std::make_unique<blasius_sparse_plan>();
        made->operation = Operation::spgemm;
        made->a = {.mat = a, .op = op_a};
        made->b = {.mat = b, .op = op_b};
        return finishPlan(plan, std::move(made), nnz);
    });
}

blasius_sparse_status blasius_sparse_add_plan_s(blasius_sparse_plan** plan, blasius_sparse_op op, float alpha, const blasius_sparse_mat* a,
                                                const blasius_sparse_mat* b, std::int64_t* nnz) {
    return addPlan(sp::Dtype::s, plan, op, &alpha, a, b, nnz);
}

blasius_sparse_status blasius_sparse_add_plan_d(blasius_sparse_plan** plan, blasius_sparse_op op, double alpha, const blasius_sparse_mat* a,
                                                const blasius_sparse_mat* b, std::int64_t* nnz) {
    return addPlan(sp::Dtype::d, plan, op, &alpha, a, b, nnz);
}

blasius_sparse_status blasius_sparse_add_plan_c(blasius_sparse_plan** plan, blasius_sparse_op op, const void* alpha,
                                                const blasius_sparse_mat* a, const blasius_sparse_mat* b, std::int64_t* nnz) {
    return addPlan(sp::Dtype::c, plan, op, alpha, a, b, nnz);
}

blasius_sparse_status blasius_sparse_add_plan_z(blasius_sparse_plan** plan, blasius_sparse_op op, const void* alpha,
                                                const blasius_sparse_mat* a, const blasius_sparse_mat* b, std::int64_t* nnz) {
    return addPlan(sp::Dtype::z, plan, op, alpha, a, b, nnz);
}

blasius_sparse_status blasius_sparse_plan_fill(blasius_sparse_plan* plan, void* offsets, void* indices, void* values) {
    if (plan == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    const bool needs_offsets = plan->nnz > 0 || plan->format != sp::Format::coo;
    if ((needs_offsets && offsets == nullptr) || (plan->nnz > 0 && (indices == nullptr || values == nullptr))) {
        return BLASIUS_SPARSE_INVALID_ARG;
    }
    return guarded([&]() -> blasius_sparse_status {
        if (plan->a.outdated() || plan->b.outdated()) {
            if (const auto st = makeLines(*plan); st != BLASIUS_SPARSE_OK) { return st; }
        }
        sp::writeLines(plan->lines, plan->format, plan->a.mat->view, offsets, indices, values);
        return BLASIUS_SPARSE_OK;
    });
}

blasius_sparse_status blasius_sparse_plan_destroy(blasius_sparse_plan* plan) {
    if (plan == nullptr) { return BLASIUS_SPARSE_INVALID_ARG; }
    const std::unique_ptr<blasius_sparse_plan> owned{plan};
    return BLASIUS_SPARSE_OK;
}

} // extern "C"

// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_stored.hpp
 * @brief A generated sparse matrix in any format, with any attributes, index base and pair of index
 *        widths, and the dense matrix it stands for.
 *
 * The dense form comes from the list of entries the arrays were built from, never from the arrays,
 * so a mistake in reading a format can't be made twice.
 */
#ifndef BLASIUS_SPARSE_TEST_SPARSE_STORED_HPP
#define BLASIUS_SPARSE_TEST_SPARSE_STORED_HPP
#include <algorithm>
#include <array>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <numeric>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "test_sparse_support.hpp"

namespace sparse_test {

/** @brief The blocks of a BSR matrix. */
struct Blocks {
    int rows{2};
    int cols{2};
    blasius_sparse_layout layout{BLASIUS_SPARSE_ROW_MAJOR};

    /** @brief Where the entry at @p row and @p col of a block is in its values. */
    [[nodiscard]] std::size_t place(std::size_t row, std::size_t col) const {
        return layout == BLASIUS_SPARSE_ROW_MAJOR ? (row * static_cast<std::size_t>(cols)) + col
                                                  : row + (col * static_cast<std::size_t>(rows));
    }
    /** @brief The number of values in a block. */
    [[nodiscard]] std::size_t size() const { return static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols); }
};

/** @brief What a matrix is besides its size and datatype. */
struct Traits {
    blasius_sparse_format format{BLASIUS_SPARSE_FORMAT_CSR};
    blasius_sparse_kind kind{BLASIUS_SPARSE_KIND_GENERAL};
    blasius_sparse_fill fill{BLASIUS_SPARSE_FILL_NONE};
    blasius_sparse_diag diag{BLASIUS_SPARSE_DIAG_NON_UNIT};
    int base{0};
    bool duplicates{true}; /**< whether some entries share a row and a column */
    bool ordered{false};   /**< whether the entries come by rows and columns; else in any order */
    Blocks blocks{};       /**< of BSR; no meaning for another format */

    /** @brief The traits in a failure message. */
    [[nodiscard]] std::string text() const {
        constexpr std::array formats{"csr", "csc", "coo", "bsr"};
        constexpr std::array kinds{"general", "symmetric", "hermitian", "triangular"};
        constexpr std::array fills{"", " lower", " upper"};
        const std::string shape = format != BLASIUS_SPARSE_FORMAT_BSR ? ""
                                                                      : " " + std::to_string(blocks.rows) + "x" +
                std::to_string(blocks.cols) + (blocks.layout == BLASIUS_SPARSE_ROW_MAJOR ? " by rows" : " by columns");
        return std::string{formats.at(static_cast<std::size_t>(format))} + shape + " " + kinds.at(static_cast<std::size_t>(kind)) +
            fills.at(static_cast<std::size_t>(fill)) + (diag == BLASIUS_SPARSE_DIAG_UNIT ? " unit" : "") + " base " + std::to_string(base) +
            (duplicates ? " duplicates" : "") + (ordered ? " ordered" : "");
    }
};

/** @brief @p v's complex conjugate; a real value is its own. */
template <class T>
T conjugate(const T& v) {
    if constexpr (is_complex<T>) {
        return T{v.real(), -v.imag()};
    } else {
        return v;
    }
}

/**
 * @brief A matrix of @p T with @p Offset and @p Index integers that uses all the freedom the
 *        contract gives: empty rows and columns, entries in any order, duplicates, and entries in
 *        the triangle that is not read.
 *
 * A matrix that is not general is square and has a dominant diagonal, so a triangular solve with it
 * is well conditioned. The entries of BSR are the values of its blocks, with the zeros that fill them,
 * and its size is rounded up to whole blocks.
 */
template <class T, class Offset, class Index = Offset>
struct Stored {
    using value_type = T;
    struct Entry {
        std::size_t row{0};
        std::size_t col{0};
        T value{};
    };

    std::size_t rows;
    std::size_t cols;
    Traits traits;
    std::vector<Entry> entries; /**< in the order of the arrays */
    std::vector<Offset> offsets;
    std::vector<Index> indices;
    std::vector<T> values;

    Stored(std::size_t m, std::size_t n, std::size_t per_row, const Traits& t) : rows(m), cols(n), traits(t) {
        Numbers numbers;
        const bool general = t.kind == BLASIUS_SPARSE_KIND_GENERAL;
        if (t.format == BLASIUS_SPARSE_FORMAT_BSR) {
            const auto roundUp = [](std::size_t& size, int to) {
                size += (static_cast<std::size_t>(to) - (size % static_cast<std::size_t>(to))) % static_cast<std::size_t>(to);
            };
            const int both = std::lcm(t.blocks.rows, t.blocks.cols);
            roundUp(rows, general ? t.blocks.rows : both);
            roundUp(cols, general ? t.blocks.cols : both);
            m = rows;
            n = cols;
        }
        for (std::size_t i = 0; i < m; ++i) {
            const std::size_t count = i % 5 == 3 ? 0 : 1 + numbers.integer(per_row);
            for (std::size_t k = 0; k < count; ++k) {
                const auto j = numbers.integer(n);
                const auto repeats = [&](const Entry& e) { return e.row == i && e.col == j; };
                if ((!general && i == j) || (!t.duplicates && std::ranges::any_of(entries, repeats))) { continue; }
                const T scale(static_cast<Real<T>>(general ? 1.0 : 0.03125));
                entries.push_back({i, j, scale * numbers.value<T>()});
                if (t.duplicates && k % 4 == 1) { entries.push_back({i, j, scale * numbers.value<T>()}); }
            }
            if (general) { continue; }
            // The diagonal, in two parts when duplicates are wanted.
            const T d = t.kind == BLASIUS_SPARSE_KIND_HERMITIAN ? T(static_cast<Real<T>>(3 + numbers.integer(3)))
                                                                : T(static_cast<Real<T>>(6)) + numbers.value<T>();
            entries.push_back({i, i, d});
            if (t.duplicates && i % 3 == 1) { entries.push_back({i, i, T(static_cast<Real<T>>(0.5))}); }
        }
        // In any order: rotated within the rows, and across them for COO.
        if (t.ordered) {
            std::ranges::stable_sort(entries, {}, [](const Entry& e) { return std::pair{e.row, e.col}; });
        }
        for (std::size_t k = t.ordered ? 0 : entries.size(); k > 1; --k) {
            std::swap(entries[k - 1], entries[numbers.integer(k)]);
        }
        build();
    }

    /** @brief Other values in the same structure, in the same array. */
    void changeValues() {
        for (std::size_t k = 0; k < entries.size(); ++k) {
            entries[k].value = values[k] = -values[k];
        }
    }

    /** @brief Whether the attributes read @p e, or leave it out. */
    [[nodiscard]] bool reads(const Entry& e) const {
        if (traits.fill == BLASIUS_SPARSE_FILL_LOWER && e.row < e.col) { return false; }
        if (traits.fill == BLASIUS_SPARSE_FILL_UPPER && e.row > e.col) { return false; }
        return traits.diag != BLASIUS_SPARSE_DIAG_UNIT || e.row != e.col;
    }

    /** @brief op(A) as a dense row-major matrix, from the entries and what they stand for. */
    [[nodiscard]] std::vector<T> dense(blasius_sparse_op op) const {
        std::vector<T> d(rows * cols);
        const bool t = op != BLASIUS_SPARSE_NO_TRANS;
        const std::size_t width = t ? rows : cols;
        forEachTerm([&](std::size_t i, std::size_t j, const T& v) {
            d[t ? (j * width) + i : (i * width) + j] += op == BLASIUS_SPARSE_CONJ_TRANS ? conjugate(v) : v;
        });
        return d;
    }

    /** @brief Where op(A) has an entry, whatever its value: row-major ones, and zeros elsewhere. */
    [[nodiscard]] std::vector<char> pattern(blasius_sparse_op op) const {
        std::vector<char> d(rows * cols);
        const bool t = op != BLASIUS_SPARSE_NO_TRANS;
        forEachTerm([&](std::size_t i, std::size_t j, const T& /*v*/) { d[t ? (j * rows) + i : (i * cols) + j] = 1; });
        return d;
    }

    /** @brief Call `add(row, col, value)` for terms that add up to A, from the entries and what they stand for. */
    template <class F>
    void forEachTerm(F&& add) const {
        const bool unit = traits.diag == BLASIUS_SPARSE_DIAG_UNIT;
        for (const auto& e : entries) {
            if (!reads(e)) { continue; }
            const auto& [i, j, v] = e;
            add(i, j, v);
            if (i == j) { continue; }
            if (traits.kind == BLASIUS_SPARSE_KIND_SYMMETRIC) { add(j, i, v); }
            if (traits.kind == BLASIUS_SPARSE_KIND_HERMITIAN) { add(j, i, conjugate(v)); }
        }
        for (std::size_t i = 0; unit && i < rows; ++i) {
            add(i, i, T(static_cast<Real<T>>(1)));
        }
    }

    /** @brief The descriptor of these arrays. */
    [[nodiscard]] blasius_sparse_desc desc() const {
        blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        d.format = traits.format;
        d.dtype = dtypeOf<T>();
        d.offset_width = std::is_same_v<Offset, int> ? BLASIUS_WIDTH_LP64 : BLASIUS_WIDTH_ILP64;
        d.index_width = std::is_same_v<Index, int> ? BLASIUS_WIDTH_LP64 : BLASIUS_WIDTH_ILP64;
        d.index_base = traits.base;
        d.kind = traits.kind;
        d.fill = traits.fill;
        d.diag = traits.diag;
        d.rows = static_cast<blasius_int64>(rows);
        d.cols = static_cast<blasius_int64>(cols);
        d.nnz = static_cast<blasius_int64>(indices.size());
        if (traits.format == BLASIUS_SPARSE_FORMAT_BSR) {
            d.block_rows = traits.blocks.rows;
            d.block_cols = traits.blocks.cols;
            d.block_layout = traits.blocks.layout;
        }
        d.offsets = offsets.data();
        d.indices = indices.data();
        d.values = values.data();
        return d;
    }

    /** @brief A matrix over these arrays. */
    [[nodiscard]] blasius_sparse_mat* create() const {
        const auto d = desc();
        blasius_sparse_mat* mat = nullptr;
        REQUIRE(blasius_sparse_create(&mat, &d) == BLASIUS_SPARSE_OK);
        return mat;
    }

    /** @brief Make the arrays of the entries in the matrix's format. */
    void build() {
        offsets.clear();
        indices.clear();
        values.clear();
        if (traits.format == BLASIUS_SPARSE_FORMAT_BSR) {
            buildBlocks();
            return;
        }
        const bool coo = traits.format == BLASIUS_SPARSE_FORMAT_COO;
        const bool by_cols = traits.format == BLASIUS_SPARSE_FORMAT_CSC;
        const auto line = [by_cols](const Entry& e) { return by_cols ? e.col : e.row; };
        if (!coo) {
            std::ranges::stable_sort(entries, {}, line);
            offsets.assign((by_cols ? cols : rows) + 1, static_cast<Offset>(traits.base));
            for (const auto& e : entries) {
                for (std::size_t i = line(e) + 1; i < offsets.size(); ++i) {
                    ++offsets[i];
                }
            }
        }
        for (const auto& e : entries) {
            if (coo) { offsets.push_back(static_cast<Offset>(e.row) + traits.base); }
            indices.push_back(static_cast<Index>(by_cols ? e.row : e.col) + traits.base);
            values.push_back(e.value);
        }
    }

    /**
     * @brief The same for BSR: the first block at a place that has no entry there yet takes an entry, so
     *        repeated entries make repeated blocks. The entries become the values of the blocks.
     */
    void buildBlocks() {
        const Blocks& shape = traits.blocks;
        const auto height = static_cast<std::size_t>(shape.rows);
        const auto width = static_cast<std::size_t>(shape.cols);
        struct Block {
            std::size_t row{0};
            std::size_t col{0};
            std::vector<T> values;
            std::vector<char> taken;
        };
        std::vector<Block> blocks;
        for (const auto& e : entries) {
            const std::size_t at = shape.place(e.row % height, e.col % width);
            const auto fits = [&](const Block& b) { return b.row == e.row / height && b.col == e.col / width && b.taken[at] == 0; };
            auto block = std::ranges::find_if(blocks, fits);
            if (block == blocks.end()) {
                block =
                    blocks.insert(block, {e.row / height, e.col / width, std::vector<T>(shape.size()), std::vector<char>(shape.size())});
            }
            block->values[at] = e.value;
            block->taken[at] = 1;
        }
        if (traits.ordered) {
            std::ranges::stable_sort(blocks, {}, [](const Block& b) { return std::pair{b.row, b.col}; });
        } else {
            std::ranges::stable_sort(blocks, {}, &Block::row);
        }

        entries.clear();
        offsets.assign((rows / height) + 1, static_cast<Offset>(traits.base));
        for (const auto& b : blocks) {
            for (std::size_t i = b.row + 1; i < offsets.size(); ++i) {
                ++offsets[i];
            }
            indices.push_back(static_cast<Index>(b.col) + traits.base);
            values.insert(values.end(), b.values.begin(), b.values.end());
            const std::size_t first = entries.size();
            entries.resize(first + shape.size());
            for (std::size_t i = 0; i < height; ++i) {
                for (std::size_t j = 0; j < width; ++j) {
                    const std::size_t at = shape.place(i, j);
                    entries[first + at] = {(b.row * height) + i, (b.col * width) + j, b.values[at]};
                }
            }
        }
    }
};

inline constexpr std::array kFormats{
    BLASIUS_SPARSE_FORMAT_CSR,
    BLASIUS_SPARSE_FORMAT_CSC,
    BLASIUS_SPARSE_FORMAT_COO,
    BLASIUS_SPARSE_FORMAT_BSR,
};

/** @brief Blocks of both layouts, square ones, both ways of not being square, and single entries. */
inline constexpr std::array<Blocks, 6> kBlocks{
    {
     {.rows = 2, .cols = 2, .layout = BLASIUS_SPARSE_ROW_MAJOR},
     {.rows = 2, .cols = 2, .layout = BLASIUS_SPARSE_COL_MAJOR},
     {.rows = 3, .cols = 3, .layout = BLASIUS_SPARSE_COL_MAJOR},
     {.rows = 2, .cols = 3, .layout = BLASIUS_SPARSE_ROW_MAJOR},
     {.rows = 3, .cols = 1, .layout = BLASIUS_SPARSE_COL_MAJOR},
     {.rows = 1, .cols = 1, .layout = BLASIUS_SPARSE_ROW_MAJOR},
     },
};

/** @brief Every kind with every triangle and diagonal it can have, in @p format. */
inline std::vector<Traits> everyKind(blasius_sparse_format format, int base, bool duplicates, const Blocks& blocks = {}) {
    std::vector<Traits> all{
        {.format = format, .base = base, .duplicates = duplicates, .blocks = blocks},
    };
    for (const auto kind : {BLASIUS_SPARSE_KIND_SYMMETRIC, BLASIUS_SPARSE_KIND_HERMITIAN, BLASIUS_SPARSE_KIND_TRIANGULAR}) {
        for (const auto fill : {BLASIUS_SPARSE_FILL_LOWER, BLASIUS_SPARSE_FILL_UPPER}) {
            for (const auto diag : {BLASIUS_SPARSE_DIAG_NON_UNIT, BLASIUS_SPARSE_DIAG_UNIT}) {
                all.push_back(
                    {.format = format, .kind = kind, .fill = fill, .diag = diag, .base = base, .duplicates = duplicates, .blocks = blocks});
            }
        }
    }
    return all;
}

/** @brief Every format, kind and base, and BSR with every one of kBlocks. */
inline std::vector<Traits> everyMatrix(bool duplicates) {
    std::vector<Traits> all;
    for (const auto format : kFormats) {
        for (const int base : {0, 1}) {
            for (const auto& blocks : kBlocks) {
                const auto kinds = everyKind(format, base, duplicates, blocks);
                all.insert(all.end(), kinds.begin(), kinds.end());
                if (format != BLASIUS_SPARSE_FORMAT_BSR) { break; }
            }
        }
    }
    return all;
}

/** @brief The arrays a conversion plan of a Stored matrix filled. */
template <class M>
struct Converted {
    std::vector<typename decltype(M::offsets)::value_type> offsets;
    std::vector<typename decltype(M::indices)::value_type> indices;
    std::vector<typename M::value_type> values;
};

/** @brief Fill @p plan, of @p nnz entries and @p lines lines, into arrays of just the size for @p format. */
template <class M>
Converted<M> filled(blasius_sparse_plan* plan, blasius_int64 nnz, std::size_t lines, blasius_sparse_format format,
                    std::size_t block_size = 1) {
    const auto n = static_cast<std::size_t>(nnz);
    Converted<M> c;
    c.offsets.assign(format == BLASIUS_SPARSE_FORMAT_COO ? n : lines + 1, -1);
    c.indices.assign(n, -1);
    c.values.assign(n * block_size, unread<typename M::value_type>());
    REQUIRE(blasius_sparse_plan_fill(plan, c.offsets.data(), c.indices.data(), c.values.data()) == BLASIUS_SPARSE_OK);
    return c;
}

/**
 * @brief Call `visit(line, index, k)` for each index of the arrays @p c of a compressed format with
 *        indices below @p inner, and check what every new matrix promises: zero-based offsets, and the
 *        indices of a line in ascending order, each once.
 */
template <class M, class F>
void forEachIndex(const Converted<M>& c, std::size_t inner, F&& visit) {
    REQUIRE(c.offsets.front() == 0);
    REQUIRE(static_cast<std::size_t>(c.offsets.back()) == c.indices.size());
    for (std::size_t line = 0; line + 1 < c.offsets.size(); ++line) {
        const auto first = static_cast<std::size_t>(c.offsets[line]);
        for (auto k = first; k < static_cast<std::size_t>(c.offsets[line + 1]); ++k) {
            const auto index = static_cast<std::size_t>(c.indices[k]);
            if (index >= inner || (k > first && c.indices[k - 1] >= c.indices[k])) {
                FAIL("index " << c.indices[k] << " in line " << line);
            }
            visit(line, index, k);
        }
    }
}

/** @brief The block shape to convert a matrix of this size to: not square where the size lets it. */
inline Blocks blocksFor(std::size_t rows, std::size_t cols, blasius_sparse_layout layout) {
    std::size_t height = 1;
    std::size_t width = 1;
    for (std::size_t p = 2; p <= 5; ++p) {
        if (rows % p == 0 && height == 1) { height = p; }
        if (cols % p == 0) { width = p; }
    }
    return {.rows = static_cast<int>(height), .cols = static_cast<int>(width), .layout = layout};
}

/**
 * @brief The dense form of what @p c, op(@p a) in @p format, stands for.
 *
 * It also checks what every conversion promises: zero-based, in order, each place once, and no entry
 * that the attributes leave out (BSR: a zero there).
 */
template <class M, class T = M::value_type>
std::vector<T> denseOf(const M& a, const Converted<M>& c, blasius_sparse_format format, const Blocks& blocks, blasius_sparse_op op) {
    const bool t = op != BLASIUS_SPARSE_NO_TRANS;
    auto result = a;
    result.rows = t ? a.cols : a.rows;
    result.cols = t ? a.rows : a.cols;
    if (t && a.traits.fill != BLASIUS_SPARSE_FILL_NONE) {
        result.traits.fill = a.traits.fill == BLASIUS_SPARSE_FILL_LOWER ? BLASIUS_SPARSE_FILL_UPPER : BLASIUS_SPARSE_FILL_LOWER;
    }
    result.entries.clear();
    if (format == BLASIUS_SPARSE_FORMAT_COO) {
        for (std::size_t k = 0; k < c.values.size(); ++k) {
            const auto row = static_cast<std::size_t>(c.offsets[k]);
            const auto col = static_cast<std::size_t>(c.indices[k]);
            REQUIRE((row < result.rows && col < result.cols));
            result.entries.push_back({row, col, c.values[k]});
        }
        const auto place = [](const auto& e) { return std::pair{e.row, e.col}; };
        REQUIRE(std::ranges::adjacent_find(result.entries, std::ranges::greater_equal{}, place) == result.entries.end());
    } else if (format == BLASIUS_SPARSE_FORMAT_BSR) {
        const auto height = static_cast<std::size_t>(blocks.rows);
        const auto width = static_cast<std::size_t>(blocks.cols);
        forEachIndex(c, result.cols / width, [&](std::size_t line, std::size_t index, std::size_t k) {
            for (std::size_t i = 0; i < height; ++i) {
                for (std::size_t j = 0; j < width; ++j) {
                    const typename M::Entry e{(line * height) + i, (index * width) + j, c.values[(k * blocks.size()) + blocks.place(i, j)]};
                    if (result.reads(e)) {
                        result.entries.push_back(e);
                    } else if (e.value != T{}) {
                        FAIL("a value at " << e.row << ", " << e.col);
                    }
                }
            }
        });
    } else {
        const bool by_cols = format == BLASIUS_SPARSE_FORMAT_CSC;
        forEachIndex(c, by_cols ? result.rows : result.cols, [&](std::size_t line, std::size_t index, std::size_t k) {
            result.entries.push_back({by_cols ? index : line, by_cols ? line : index, c.values[k]});
        });
    }
    REQUIRE(std::ranges::none_of(result.entries, [&](const auto& e) { return !result.reads(e); }));
    return result.dense(BLASIUS_SPARSE_NO_TRANS);
}

/** @brief Every conversion of a matrix, before and after its values change, beside the dense oracle. */
template <class M, class T = M::value_type>
Outputs<T> conversions(M& a, blasius_sparse_mat* mat) {
    Outputs<T> all;
    const auto check = [&](blasius_sparse_format format, blasius_sparse_layout layout, blasius_sparse_op op) {
        const bool t = op != BLASIUS_SPARSE_NO_TRANS;
        const bool bsr = format == BLASIUS_SPARSE_FORMAT_BSR;
        const std::size_t rows = t ? a.cols : a.rows;
        const std::size_t cols = t ? a.rows : a.cols;
        const auto blocks = bsr ? blocksFor(rows, cols, layout) : Blocks{.rows = 1, .cols = 1, .layout = layout};
        CAPTURE(static_cast<int>(format), static_cast<int>(op), blocks.rows, blocks.cols, static_cast<int>(layout));
        blasius_sparse_plan* plan = nullptr;
        blasius_int64 nnz = -1;
        REQUIRE((bsr ? blasius_sparse_convert_bsr_plan(&plan, op, mat, blocks.rows, blocks.cols, layout, &nnz)
                     : blasius_sparse_convert_plan(&plan, op, mat, format, &nnz)) == BLASIUS_SPARSE_OK);
        const std::size_t lines = format == BLASIUS_SPARSE_FORMAT_CSC ? cols : rows / static_cast<std::size_t>(blocks.rows);
        const auto fill = [&] {
            all.append(denseOf(a, filled<M>(plan, nnz, lines, format, blocks.size()), format, blocks, op), a.dense(op));
        };
        fill();
        a.changeValues();
        REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
        fill();
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    };
    for (const auto op : kOps) {
        for (const auto format : kFormats) {
            check(format, BLASIUS_SPARSE_ROW_MAJOR, op);
        }
        check(BLASIUS_SPARSE_FORMAT_BSR, BLASIUS_SPARSE_COL_MAJOR, op);
    }
    return all;
}

} // namespace sparse_test

#endif // BLASIUS_SPARSE_TEST_SPARSE_STORED_HPP

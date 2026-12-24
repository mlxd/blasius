// SPDX-License-Identifier: Apache-2.0
/**
 * @file conversion.cpp
 * @brief The implementation of conversion.hpp.
 */
#include "conversion.hpp"

#include <algorithm>
#include <complex>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>
#include <utility>

#include "stored_entries.hpp"

namespace blasius::sparse {

Op rowsOperation(Format format, Op op) {
    if (format != Format::csc) { return op; }
    return op == Op::no_trans ? Op::trans : Op::no_trans; // orderedLines() conjugates what is left to
}

Lines orderedLines(const MatrixView& made, Format format, Op op, const MatrixView& source) {
    const Op held = rowsOperation(format, op);
    const bool conjugate = op == Op::conj_trans && held != Op::conj_trans;
    return withValueType(source.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
        OwnedCsr<T> by_rows;
        auto csr = made;
        if (made.format != Format::csr) {
            by_rows = withIndexTypes(made, [&]<class Offset, class Index>(std::type_identity<Offset>, std::type_identity<Index>) {
                return storedByRows<T, Offset, Index>(Op::no_trans, made);
            });
            csr = by_rows.view(made);
        }
        return withIndexTypes(csr, [&]<class Offset, class Index>(std::type_identity<Offset>, std::type_identity<Index>) {
            Lines lines;
            lines.offsets.reserve(static_cast<std::size_t>(csr.rows) + 1);
            lines.indices.reserve(static_cast<std::size_t>(csr.nnz));
            std::vector<T> kept;
            kept.reserve(static_cast<std::size_t>(csr.nnz));
            std::vector<std::pair<long long, T>> line; // the place in the line, and the value
            for (long long i = 0; i < csr.rows; ++i) {
                line.clear();
                forEachInLine<T, Offset, Index>(csr, i, [&](long long j, const T& v) {
                    if (held == Op::no_trans ? isRead(source, i, j) : isRead(source, j, i)) { line.emplace_back(j, v); }
                });
                // Stable, so that equal places are summed in the order the provider gave them.
                std::ranges::stable_sort(line, {}, &std::pair<long long, T>::first);
                const auto start = lines.indices.size();
                for (const auto& [j, v] : line) {
                    if (lines.indices.size() > start && lines.indices.back() == j) {
                        kept.back() += v;
                    } else {
                        lines.indices.push_back(j);
                        kept.push_back(v);
                    }
                }
                lines.offsets.push_back(static_cast<std::int64_t>(lines.indices.size()));
            }
            if constexpr (!std::is_floating_point_v<T>) {
                if (conjugate) {
                    for (auto& v : kept) {
                        v = std::conj(v);
                    }
                }
            }
            lines.values.resize(kept.size() * sizeof(T));
            if (!kept.empty()) { std::memcpy(lines.values.data(), kept.data(), lines.values.size()); }
            return lines;
        });
    });
}

Lines inBlocks(const Lines& csr, long long cols, Dtype dtype, const BlockShape& block) {
    const std::int64_t size = std::int64_t{block.rows} * block.cols;
    return withValueType(dtype, [&]<class T>(std::type_identity<T> /*type*/) {
        const auto block_lines = static_cast<std::int64_t>(csr.offsets.size() - 1) / block.rows;
        const auto entriesOf = [&](std::int64_t line, auto&& visit) {
            for (std::int64_t i = line * block.rows; i < (line + 1) * block.rows; ++i) {
                for (std::int64_t k = csr.offsets[i]; k < csr.offsets[i + 1]; ++k) {
                    visit(i % block.rows, k);
                }
            }
        };

        // Which blocks there are, line by line in ascending order, and where each one is.
        Lines out;
        std::vector<std::int64_t> place(static_cast<std::size_t>(cols / block.cols), -1);
        for (std::int64_t line = 0; line < block_lines; ++line) {
            const std::int64_t first = out.offsets.back();
            entriesOf(line, [&](std::int64_t /*row*/, std::int64_t k) {
                const std::int64_t col = csr.indices[k] / block.cols;
                if (place[col] < first) {
                    place[col] = first; // seen; its place is known once they are in order
                    out.indices.push_back(col);
                }
            });
            std::ranges::sort(out.indices.begin() + first, out.indices.end());
            out.offsets.push_back(static_cast<std::int64_t>(out.indices.size()));
        }
        if (out.nnz() > std::numeric_limits<std::ptrdiff_t>::max() / static_cast<std::ptrdiff_t>(sizeof(T)) / size) {
            throw std::bad_alloc();
        }
        out.values.resize(static_cast<std::size_t>(out.nnz() * size) * sizeof(T)); // all bits zero, which is the value zero

        for (std::int64_t line = 0; line < block_lines; ++line) {
            for (std::int64_t k = out.offsets[line]; k < out.offsets[line + 1]; ++k) {
                place[out.indices[k]] = k;
            }
            entriesOf(line, [&](std::int64_t row, std::int64_t k) {
                const std::int64_t col = csr.indices[k] % block.cols;
                const std::int64_t at = block.layout == Layout::row_major ? (row * block.cols) + col : row + (col * block.rows);
                const std::int64_t to = (place[csr.indices[k] / block.cols] * size) + at;
                std::memcpy(&out.values[static_cast<std::size_t>(to) * sizeof(T)], &csr.values[static_cast<std::size_t>(k) * sizeof(T)],
                            sizeof(T));
            });
        }
        return out;
    });
}

void writeLines(const Lines& lines, Format format, const MatrixView& source, void* offsets, void* indices, void* values) {
    withIndexTypes(source, [&]<class Offset, class Index>(std::type_identity<Offset>, std::type_identity<Index>) {
        auto* out = static_cast<Offset*>(offsets);
        if (format == Format::coo) {
            for (std::size_t line = 0; line + 1 < lines.offsets.size(); ++line) {
                out = std::fill_n(out, lines.offsets[line + 1] - lines.offsets[line], static_cast<Offset>(line));
            }
        } else {
            std::ranges::transform(lines.offsets, out, [](std::int64_t v) { return static_cast<Offset>(v); });
        }
        std::ranges::transform(lines.indices, static_cast<Index*>(indices), [](std::int64_t v) { return static_cast<Index>(v); });
    });
    if (!lines.values.empty()) { std::memcpy(values, lines.values.data(), lines.values.size()); }
}

} // namespace blasius::sparse

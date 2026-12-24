// SPDX-License-Identifier: Apache-2.0
/**
 * @file routine_index.cpp
 * @brief The dense routine index's name lookup (routine_index.hpp); the name table itself is
 *        generated (generated/dense_routines.hpp).
 */
#include "routine_index.hpp"

#include <unordered_map>

namespace blasius::detail {

const char* routineName(DenseRoutine routine) { return kRoutineNames[static_cast<std::size_t>(routine)].data(); }

std::optional<DenseRoutine> findDenseRoutine(std::string_view base_name) {
    static const auto index = [] {
        std::unordered_map<std::string_view, DenseRoutine> m;
        m.reserve(kDenseRoutineCount);
        for (std::size_t i = 0; i < kDenseRoutineCount; ++i) {
            m.emplace(kRoutineNames[i], static_cast<DenseRoutine>(i));
        }
        return m;
    }();
    if (const auto it = index.find(base_name); it != index.end()) { return it->second; }
    return std::nullopt;
}

} // namespace blasius::detail

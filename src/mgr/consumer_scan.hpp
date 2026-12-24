// SPDX-License-Identifier: Apache-2.0
/**
 * @file consumer_scan.hpp
 * @brief The read-only Consumer scan: which Consumers Bypass BLASius
 *        (ADR 0002, ADR 0009).
 *
 *        A Consumer, for this scan, is a loaded object that names a BLASius
 *        library (`libblasius`, `libblasius_override` or a drop-in library) as a
 *        dependency (DT_NEEDED; LC_LOAD_DYLIB on Mach-O). For each one, its dynamic
 *        relocations against the standard CBLAS and LAPACKE names (LP64, and
 *        `_64` for ILP64) are read, and every one bound to an object other
 *        than BLASius is a Bypass: a `direct` Consumer (a provider ahead on
 *        the link line) or an `override` Consumer (loader order, LD_PRELOAD).
 *        A lazy slot not yet bound is reported where the loader would bind it.
 *
 *        The scan writes nothing. It runs at Swap prepare and at first-use
 *        resolution (DispatchTable::swapLocked), never per call, and is
 *        skipped when no object has been loaded or unloaded since the last
 *        one: dl_iterate_phdr's dlpi_adds and dlpi_subs on Linux,
 *        dyld's add-image and remove-image callbacks on macOS.
 *
 *        Best-effort, dynamic Bypass only. A Consumer loaded after a Swap is
 *        seen at the next one. A static Bypass leaves no relocation and is
 *        invisible here; blasius_check_names flags it at link time.
 *
 *        bypassesOfAllModules() asks the wider question of a program BLASius was
 *        slipped under (a drop-in library, ADR 0017): which loaded objects of any
 *        kind, linked to BLASius or not, still call another BLAS or LAPACK, under
 *        any spelling. It scans at each call, only when asked, and only on Linux.
 *
 *        Tested on Linux (ELF64, x86_64 and aarch64) and on macOS (Mach-O,
 *        x86_64). Elsewhere the scan finds nothing.
 */
#ifndef BLASIUS_MGR_CONSUMER_SCAN_HPP
#define BLASIUS_MGR_CONSUMER_SCAN_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "provider_config.hpp"

namespace blasius {

/**
 * @brief One Consumer whose standard-name references at one index width bind outside BLASius, and
 *        the object they bind to (GLOSSARY: Bypass).
 */
struct BypassEntry {
    std::string consumer;    /**< the Consumer's path */
    std::string object;      /**< the object those references bind to */
    std::size_t routines{0}; /**< distinct routines of this width bound there */
};

namespace detail {

/**
 * @brief The Bypasses at `width` among the objects loaded now: the last scan's result when no
 *        object has been loaded or unloaded since, otherwise a new scan.
 *
 * Sorted by Consumer, then object. Thread-safe; never throws (an allocation failure gives an empty
 * list).
 */
std::vector<BypassEntry> bypassesAt(config::IndexWidth width);

/**
 * @brief The Bypasses at `width` among all objects loaded now, whether or not they depend on a
 *        BLASius library; nullopt where this platform has no such scan.
 *
 * Counted besides the standard C names: the Fortran ones (`dgemm_`, `dgemm_64_`), the `64_` suffix,
 * and both under the prefix `scipy_`. A `scipy_` name BLASius doesn't have counts too when a
 * provider serves it. An object that defines at least as many BLAS and LAPACK names as it takes
 * from elsewhere is a provider, such as a libcblas over a libblas: its calls are its own business
 * and are left out.
 *
 * Sorted by Consumer, then object. Scans at each call and leaves the result of bypassesAt() alone.
 * Thread-safe; throws std::bad_alloc.
 */
std::optional<std::vector<BypassEntry>> bypassesOfAllModules(config::IndexWidth width);

/**
 * @brief Whether `path` (or a bare file name) names a BLASius library: `libblasius`,
 *        `libblasius_override` or a drop-in library (`libblasius_scipy_lp64`,
 *        `libblasius_scipy_ilp64`), any version or extension.
 *
 * The Shipped baseline libraries (`libblasius_openblas_*`) are providers, not BLASius. A drop-in
 * library called `libblas.so.3` is not recognised here, since a real provider has that name too:
 * definedByBlasius() (preload_source.hpp) asks the object.
 */
bool isBlasiusLibraryName(std::string_view path);

/** @brief Test hook: full scans run in this process so far (skipped scans don't count). */
std::uint64_t consumerScanCount();

/**
 * @brief Benchmark hook: run a full scan now, ignoring the skip, and return its duration in
 *        nanoseconds.
 *
 * The result replaces the cached one.
 */
std::uint64_t rescanConsumersForBenchmark();

} // namespace detail
} // namespace blasius

#endif // BLASIUS_MGR_CONSUMER_SCAN_HPP

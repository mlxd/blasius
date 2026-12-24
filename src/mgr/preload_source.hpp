// SPDX-License-Identifier: Apache-2.0
/**
 * @file preload_source.hpp
 * @brief The `preload` provider source (ADR 0002):
 *        `LD_PRELOAD` override as a configuration choice, through dispatch.
 *
 *        A Slot is served by the source only when its provider identity
 *        selects it: the provider word `preload`, or `binding=preload` in its
 *        spec, from any configuration source and with no rank of its own. The
 *        process-wide `preload` field (`named`, `global`, `named,global` or
 *        `none`; `named` when unset) only says what "preload" means then.
 *
 *        - `named`: the objects in `LD_PRELOAD` (`DYLD_INSERT_LIBRARIES` on
 *          macOS), reached by handle with `dlopen(entry, RTLD_NOLOAD)` and
 *          taken in order. Objects that define no dense name are skipped, and
 *          so are BLASius's own.
 *        - `global`: `dlsym(RTLD_DEFAULT)`, the definition's object found with
 *          `dladdr`, skipping BLASius's own objects.
 *        - A list falls through once per width, when the Slot prepares: the
 *          first source that yields an object wins the whole width, and a
 *          routine that object lacks is a Gap. Never per routine.
 *        - `RTLD_NEXT`, `/etc/ld.so.preload` and `ld.so --preload` are not
 *          supported.
 *
 *        Width and Symbol mangling come from a preset matched on the defining
 *        object's file name or soname, or from configuration: a stated
 *        `prefix=`/`suffix=` overrides a preset's, and an object no preset
 *        recognises is taken only at a width the configuration states
 *        (provider_choice::width_stated). Otherwise it is refused. The width is
 *        never probed.
 *
 *        What the source yields is an ordinary provider (ProviderConfig with
 *        `preloaded` set): prepare adopts the mapped object, and it publishes,
 *        reports and Swaps like any other, with Binding mode `preload`.
 *
 *        Compiled in per BLASIUS_PRELOAD_SOURCES (CMake): `named;global` by
 *        default on Linux, `named` on Apple, where `global` is refused at
 *        configure time.
 */
#ifndef BLASIUS_MGR_PRELOAD_SOURCE_HPP
#define BLASIUS_MGR_PRELOAD_SOURCE_HPP

#include <string>
#include <vector>

#include "errors.hpp"
#include "provider_config.hpp"
#include "resolver.hpp"

namespace blasius::detail {

/**
 * @brief The sources this build compiled in (BLASIUS_PRELOAD_SOURCES), as config::preload_named |
 *        config::preload_global bits.
 */
unsigned compiledPreloadSources();

/**
 * @brief Test hook: behave as if the build had compiled in only `mask`; a negative value goes back
 *        to what it did compile in.
 *
 * Process-wide.
 */
void setCompiledPreloadSourcesForTesting(int mask);

/** @brief `flags` as the `preload` field writes them: "named", "named,global", "none". */
std::string preloadText(unsigned flags);

/**
 * @brief Empty when every source `flags` asks for is compiled in; otherwise the Warning text,
 *        naming BLASIUS_PRELOAD_SOURCES.
 */
std::string uncompiledPreloadNote(unsigned flags);

/**
 * @brief Whether a resolved provider choice selects the `preload` source: the provider word
 *        `preload`, or `binding=preload`.
 */
bool selectsPreload(const config::provider_choice& choice);

/** @brief What the `preload` source yields for one width. */
struct PreloadPick {
    /**
     * @brief Ok with `provider`.
     *
     * Otherwise: InvalidConfig when the configuration cannot be served (the source is off or not
     * compiled in, a contradicting spec, or a refused object), LibraryNotFound when no preloaded
     * object serves the width.
     */
    Status status{Status::Ok};
    config::ProviderConfig provider{};
    std::string detail; /**< why there is none, for logs and Slot introspection */
};

/**
 * @brief Run the sources `flags` selects (the `preload` field) for `width`, as `choice` (which
 *        selects the source) restricts them: the first object that serves the width.
 */
PreloadPick pickPreload(const config::provider_choice& choice, config::IndexWidth width, unsigned flags);

/**
 * @brief The preloaded objects (`LD_PRELOAD`; `DYLD_INSERT_LIBRARIES` on macOS), other than
 *        BLASius's own, that define dense names under plain, `_64` or `64_` names or under a
 *        preset's names for that object.
 *
 * Their paths, in preload order.
 */
std::vector<std::string> preloadsDefiningDenseNames();

/**
 * @brief Whether a preloaded object, other than BLASius's own, defines unprefixed standard names
 *        (`cblas_ddot`, `cblas_ddot_64`, `dgemm_`): it then captures another unprefixed provider
 *        loaded by path, which must be rebound or refused (ADR 0001, ADR 0002).
 */
bool unprefixedProviderPreloaded();

/**
 * @brief Whether the code at `address` is BLASius's own: in the object holding this code, or in one
 *        of its libraries: by file name or soname (isBlasiusLibraryName()), or a drop-in library by
 *        its mark, since one can be called `libblas.so.3` as a real provider is.
 *
 * Always false where the platform has no way to tell (neither ELF nor Mach-O).
 */
bool definedByBlasius(const void* address);

/**
 * @brief The path of the drop-in library among the object behind `handle` and what it needs, or
 *        empty when there is none.
 *
 * `dlsym` on a provider's handle searches the same objects, so only here can a provider's symbol be
 * a jump back into BLASius: it then calls itself without end, or, when the library has only some of
 * the names, for those routines.
 */
std::string dropinLibraryIn(void* handle);

/** @brief Whether two paths name one object (the same file once symlinks resolve). */
bool sameObjectPath(const std::string& a, const std::string& b);

} // namespace blasius::detail

#endif // BLASIUS_MGR_PRELOAD_SOURCE_HPP

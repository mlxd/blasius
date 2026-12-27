/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_private.h
 * @brief Private C entry points of libblasius: exported (under the blasius_ prefix the export list
 *        admits) for BLASius's own bindings, but not installed and not part of the public API.
 *
 * They may change at any release.
 */
#ifndef BLASIUS_PRIVATE_H
#define BLASIUS_PRIVATE_H

#include "blasius/blasius_export.h"
#include "blasius/blasius_status.h"
#include "blasius/blasius_width.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Attribute the next configuration request made on the calling thread
 * (blasius_set_*, blasius_default_*, blasius_set_config_*) to the Python
 * module `module`, defined in `file` (either may be NULL), in place of the
 * dladdr caller object. The request consumes it; a request on another thread
 * never sees it. A second call before the request replaces the first, and
 * module == file == NULL clears it.
 *
 * The Python module calls this because dladdr from inside the extension
 * finds the extension, not the Python code calling it (ADR 0005).
 */
BLASIUS_API void blasius_private_attribute_next(const char* module, const char* file);

/*
 * Hand provider discovery the lib dir of an installed wheel for the provider
 * word `word` at `width`: the Python package passes get_lib_dir() of
 * scipy-openblas32 (LP64) and scipy-openblas64 (ILP64), and the directory of
 * the mkl wheel's libmkl_rt (both), so `scipy-openblas` and `mkl`
 * can be named by word under Python (ADR 0007). Outside
 * Python `scipy-openblas` is reached by an explicit path only.
 *
 * `dir` must be an absolute path (discovery never searches the current
 * directory); NULL forgets the one set. It applies to every Slot resolved,
 * and every Swap made, after the call. Safe from any thread.
 *
 * BLASIUS_STATUS_BAD_VALUE for a NULL word, a word whose discovery takes no
 * such directory, a width other than LP64 or ILP64, or a relative `dir`.
 */
BLASIUS_API blasius_status blasius_private_set_discovery_dir(const char* word, blasius_width width, const char* dir);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* BLASIUS_PRIVATE_H */

/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_omprt.c
 * @brief A stand-in OpenMP runtime: one copy per build of this file.
 *
 * Like LLVM libomp and Intel libiomp5 it registers itself on first use, by writing the record
 * `<address>-<magic>-<name>` into `__KMP_REGISTERED_LIB_<pid>_<uid>`, where `<address>` lies inside
 * the copy (macOS: no `_<uid>`, as libomp does there). A copy that finds another copy's record aborts with `OMP: Error #15`, unless
 * KMP_DUPLICATE_LIB_OK says to carry on (as the real one does, with undefined behaviour). A mapped
 * copy that never starts writes nothing.
 *
 *   PP_RT_NAME  the copy's file name, as the record carries it
 *   PP_GNU      1: a libgomp stand-in, which exports GOMP_parallel, has no __kmpc_* and registers nothing
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PP_API __attribute__((visibility("default"), noinline))

#if !defined(PP_GNU) || !PP_GNU

/** @brief This copy's identity: the record's address points here. */
static char pp_identity;

static void pp_register(void) {
    char key[96];
    char mine[160];
#ifdef __APPLE__
    (void)snprintf(key, sizeof key, "__KMP_REGISTERED_LIB_%ld", (long)getpid());
#else
    (void)snprintf(key, sizeof key, "__KMP_REGISTERED_LIB_%ld_%ld", (long)getpid(), (long)getuid());
#endif
    (void)snprintf(mine, sizeof mine, "%p-%x-%s", (void*)&pp_identity, 0xcafe0000U, PP_RT_NAME);
    const char* seen = getenv(key);
    if (seen != NULL && strcmp(seen, mine) != 0) {
        const char* ok = getenv("KMP_DUPLICATE_LIB_OK");
        if (ok != NULL && (ok[0] == 'T' || ok[0] == 't' || ok[0] == '1')) { return; }
        (void)fprintf(stderr, "OMP: Error #15: Initializing %s, but found %s already initialized.\n", PP_RT_NAME, seen);
        abort();
    }
    (void)setenv(key, mine, 1);
}

/** @brief Starts the runtime, as the first parallel region does. */
PP_API void __kmpc_fork_call(void) { pp_register(); }

#else

/** @brief A GOMP-ABI parallel region: libgomp registers nothing, so it can sit beside any other runtime. */
PP_API void GOMP_parallel(void) {}

#endif

PP_API void omp_set_num_threads(int n) { (void)n; }
PP_API int omp_get_max_threads(void) { return 1; }

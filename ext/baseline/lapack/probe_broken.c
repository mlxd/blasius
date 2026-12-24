/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file probe_broken.c
 * @brief Probe for known_broken.txt: each routine listed there must still misbehave.
 *
 * Exit status 0 means "still broken as recorded"; 1 means upstream fixed it
 * (remove the entry and its substitute); 2 means the probe could not run.
 *
 * Built with -DBLASINT=<the width's C integer> and -DLSAMEN=<the baseline's
 * prefixed lsamen_>.
 */

#include <stdio.h>
#include <stddef.h>

/** @brief The baseline's prefixed lsamen_, called Fortran style with hidden character lengths, as gfortran makes it. */
extern BLASINT LSAMEN(const BLASINT *, const char *, const char *, size_t, size_t);

/** @brief Call lsamen_ on two equal strings: still false means still broken as recorded. */
int main(void)
{
    BLASINT n = 3;
    BLASINT same = LSAMEN(&n, "DGE", "DGE", 3, 3);
    if (same) {
        printf("lsamen_ now returns true for equal strings: upstream is fixed, "
               "drop it from known_broken.txt\n");
        return 1;
    }
    printf("lsamen_ still false for equal strings (recorded in known_broken.txt)\n");
    return 0;
}

/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file program.c
 * @brief Print which configuration file a program gets, by the origin of `threads`.
 *
 *     program [<file to give to blasius_set_config_file>]
 */
#include <stdio.h>

#include <blasius/blasius.h>

int main(int argc, char** argv) {
    if (argc > 1 && blasius_set_config_file(argv[1]) != BLASIUS_STATUS_OK) { return 2; }
    char text[4096];
    blasius_provenance p;
    if (blasius_explain(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, &p, text, sizeof text, NULL) != BLASIUS_STATUS_OK) { return 3; }
    printf("threads=%s origin=%s\n", p.value != NULL ? p.value : "(unset)", p.origin != NULL ? p.origin : "none");
    return 0;
}

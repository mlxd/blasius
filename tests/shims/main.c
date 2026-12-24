/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file main.c
 * @brief The application of the shim tests: calls the Consumer library's consumer_call().
 *
 * consumer.c and consumer_override.c are the two Consumers it is linked with.
 */
#include <stdio.h>
const char* consumer_call(void);
int main(void) {
    printf("ok %s\n", consumer_call());
    return 0;
}

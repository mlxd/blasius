/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file consumer.c
 * @brief A C Consumer of the installed `blasius` wheel (tests/python/wheel_check.py).
 *
 * It makes one BLAS call, which loads the Shipped baseline from the wheel's
 * lib/blasius/, then prints what the driver checks: the version, the result,
 * where `threads` came from (the wheel's etc/blasius/blasius.toml when the
 * driver writes one) and the libblasius files mapped into the process.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#include <blasius/blasius.h>

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    const double dot = cblas_ddot(3, x, 1, y, 1);
    printf("version %s\n", blasius_version());
    printf("ddot %g\n", dot);

    char buf[4096];
    blasius_provenance p;
    if (blasius_explain(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, &p, buf, sizeof buf, NULL) == BLASIUS_STATUS_OK) {
        printf("threads %s source %d origin %s\n", p.value ? p.value : "-", (int)p.source, p.origin ? p.origin : "-");
    }

#ifdef __APPLE__
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char* path = _dyld_get_image_name(i);
        if (path && strstr(path, "libblasius")) { printf("map %s\n", path); }
    }
#else
    FILE* maps = fopen("/proc/self/maps", "r");
    if (maps) {
        char line[4096];
        while (fgets(line, sizeof line, maps)) {
            const char* path = strchr(line, '/');
            if (path && strstr(path, "libblasius")) { printf("map %s", path); }
        }
        fclose(maps);
    }
#endif
    return dot == 32.0 ? 0 : 1;
}

/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "xxh3.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct xxh3_vec {
    size_t len;
    uint64_t want;
} xxh3_vec;

/* Reference vectors verified against libxxhash 0.8.3 XXH3_64bits() */
static const xxh3_vec VECTORS[] = {
    {0, 0x2d06800538d394c2ULL},     {1, 0xf319fe2bdfcdfebdULL},
    {2, 0x0cad2de78d2ee5ddULL},     {3, 0x7dd7769fabeb02fbULL},
    {4, 0x9a484c7dc04e9f1bULL},     {7, 0xc679e1c69795fb11ULL},
    {8, 0xe3b13736739d539eULL},     {9, 0x0fefff7719533957ULL},
    {15, 0xaff472fefd350c45ULL},    {16, 0x4fc116525b415da6ULL},
    {17, 0x8d676ab55fd41af7ULL},    {32, 0x58eb89ae9e8fbf25ULL},
    {64, 0x9336d16440f7baa8ULL},    {128, 0x8a0ec3576df640efULL},
    {129, 0xd9760908d36af617ULL},   {192, 0x11e16ad8b9e90757ULL},
    {240, 0x21bf8c5857700082ULL},   {241, 0x46ce4c7dded0c3b8ULL},
    {256, 0x55190d5627374680ULL},   {512, 0x83088daf68ac410cULL},
    {1024, 0x40e95bad19854997ULL},  {1025, 0x27088f5252e42044ULL},
    {2048, 0x98dfc541f1758599ULL},  {4096, 0xa63b8d1b62060ceaULL},
    {65536, 0xfbec6d39c1024be1ULL},
};

int main(void) {
    const size_t max_len = 65536;
    uint8_t *buf = malloc(max_len);
    if (!buf) {
        fputs("FAIL malloc\n", stderr);
        return 1;
    }
    for (size_t i = 0; i < max_len; i++) {
        buf[i] = (uint8_t)((i * 31u + 17u) & 0xffu);
    }

    int failures = 0;
    size_t n = sizeof(VECTORS) / sizeof(VECTORS[0]);
    for (size_t i = 0; i < n; i++) {
        uint64_t got = ecc2_xxh3_64bits(buf, VECTORS[i].len);
        if (got != VECTORS[i].want) {
            fprintf(stderr, "FAIL xxh3 len=%zu: got 0x%016" PRIx64 " want 0x%016" PRIx64 "\n",
                    VECTORS[i].len, got, VECTORS[i].want);
            failures++;
        }
    }

    free(buf);
    return failures == 0 ? 0 : 1;
}

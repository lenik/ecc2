/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "bch.h"
#include "xxh3.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;

static uint64_t xorshift64(void) {
    uint64_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return x;
}

static void fill_random(uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(xorshift64() & 0xffu);
    }
}

static void expect_true(const char *name, int cond) {
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", name);
        failures++;
    }
}

static void test_config(uint32_t K, uint32_t t_sub) {
    const size_t block_size = (size_t)K * ECC2_SUBBLOCK_SIZE;
    ecc2_bch_ctx *ctx = ecc2_bch_create(t_sub, ECC2_DEFAULT_GF_POLY);
    if (!ctx) {
        fprintf(stderr, "FAIL ecc2_bch_create(K=%u, t_sub=%u)\n", K, t_sub);
        failures++;
        return;
    }

    expect_true("ecc_bytes_sub == 2 * t_sub", ecc2_bch_ecc_bytes_sub(ctx) == 2u * t_sub);
    if (t_sub <= 128u) {
        expect_true("ecc_bits == 16 * t_sub", ecc2_bch_ecc_bits(ctx) == 16u * t_sub);
    }

    size_t ecc_len = (size_t)K * ecc2_bch_ecc_bytes_sub(ctx);
    uint8_t *orig = malloc(block_size);
    uint8_t *work = malloc(block_size);
    uint8_t *ecc = malloc(ecc_len);
    uint8_t *ecc_work = malloc(ecc_len);
    if (!orig || !work || !ecc || !ecc_work) {
        fprintf(stderr, "FAIL alloc\n");
        failures++;
        goto done;
    }

    fill_random(orig, block_size);
    uint64_t hash = ecc2_xxh3_64bits(orig, block_size);
    ecc2_bch_encode_block(ctx, orig, K, ecc);

    /* 1. Intact block decodes with 0 errors */
    memcpy(work, orig, block_size);
    ecc2_decode_result res;
    int rc = ecc2_bch_decode_block(ctx, work, K, ecc, &hash, &res);
    expect_true("intact decode rc==0", rc == 0 && res.data_bits_fixed == 0 && res.bad_subblocks == 0);

    /* 2. Boundary bit flips: first bit of sub 0, last bit of sub K-1 */
    memcpy(work, orig, block_size);
    work[0] ^= 0x80u;
    rc = ecc2_bch_decode_block(ctx, work, K, ecc, &hash, &res);
    expect_true("first boundary bit repaired",
                rc == 0 && res.data_bits_fixed == 1u && memcmp(work, orig, block_size) == 0);

    memcpy(work, orig, block_size);
    work[block_size - 1u] ^= 0x01u;
    rc = ecc2_bch_decode_block(ctx, work, K, ecc, &hash, &res);
    expect_true("last boundary bit repaired",
                rc == 0 && res.data_bits_fixed == 1u && memcmp(work, orig, block_size) == 0);

    if (K > 1u || t_sub >= 2u) {
        memcpy(work, orig, block_size);
        work[0] ^= 0x80u;
        work[block_size - 1u] ^= 0x01u;
        rc = ecc2_bch_decode_block(ctx, work, K, ecc, &hash, &res);
        expect_true("both boundary bits repaired",
                    rc == 0 && res.data_bits_fixed == 2u && memcmp(work, orig, block_size) == 0);
    }

    /* 3. Exact max t_sub errors in EVERY single sub-block (= K * t_sub total bit flips!) */
    memcpy(work, orig, block_size);
    uint32_t expected_flips = K * t_sub;
    for (uint32_t s = 0; s < K; s++) {
        /* Flip t_sub distinct bits in sub-block s */
        for (uint32_t e = 0; e < t_sub; e++) {
            uint32_t q = (e * 37u + s * 13u) % ECC2_SUBBLOCK_SIZE;
            uint8_t bit = (uint8_t)(1u << ((e + s) & 7u));
            work[(size_t)q * K + s] ^= bit;
        }
    }
    rc = ecc2_bch_decode_block(ctx, work, K, ecc, &hash, &res);
    if (rc != 0 || res.data_bits_fixed != expected_flips || memcmp(work, orig, block_size) != 0) {
        fprintf(stderr, "FAIL max errors K=%u t_sub=%u: rc=%d fixed=%u want=%u\n", K, t_sub, rc,
                res.data_bits_fixed, expected_flips);
        failures++;
    }

    /* 4. Errors inside stored ECC parity itself (1 bit in data + 1 bit in parity if t_sub >= 2) */
    memcpy(work, orig, block_size);
    memcpy(ecc_work, ecc, ecc_len);
    if (t_sub >= 2u) {
        work[K * 5u] ^= 0x04u;        /* 1 data bit in sub 0 */
        ecc_work[0] ^= 0x80u;         /* 1 parity bit in sub 0 */
        rc = ecc2_bch_decode_block(ctx, work, K, ecc_work, &hash, &res);
        expect_true("mixed data+parity repair",
                    rc == 0 && res.data_bits_fixed == 1u && res.parity_bits_fixed == 1u &&
                        memcmp(work, orig, block_size) == 0);
    } else {
        ecc_work[0] ^= 0x40u;
        rc = ecc2_bch_decode_block(ctx, work, K, ecc_work, &hash, &res);
        expect_true("parity-only repair",
                    rc == 0 && res.data_bits_fixed == 0u && res.parity_bits_fixed == 1u &&
                        memcmp(work, orig, block_size) == 0);
    }

    /* 5. Uncorrectable: t_sub + 1 errors in sub-block 0 must fail AND leave work untouched */
    memcpy(work, orig, block_size);
    for (uint32_t e = 0; e <= t_sub; e++) {
        uint32_t q = (e * 29u + 7u) % ECC2_SUBBLOCK_SIZE;
        work[(size_t)q * K] ^= (uint8_t)(1u << (e & 7u));
    }
    uint8_t *snapshot = malloc(block_size);
    memcpy(snapshot, work, block_size);
    rc = ecc2_bch_decode_block(ctx, work, K, ecc, &hash, &res);
    expect_true("t_sub+1 uncorrectable", rc == -1 && res.status == -1);
    expect_true("uncorrectable leaves block untouched", memcmp(work, snapshot, block_size) == 0);
    free(snapshot);

done:
    free(orig);
    free(work);
    free(ecc);
    free(ecc_work);
    ecc2_bch_destroy(ctx);
}

static void test_interleaved_burst_64k(void) {
    /* Default spec config: -s 64k -c 64 => K = 16, t_sub = 4 */
    const uint32_t K = 16u;
    const uint32_t t_sub = 4u;
    const size_t block_size = (size_t)K * ECC2_SUBBLOCK_SIZE;

    ecc2_bch_ctx *ctx = ecc2_bch_create(t_sub, ECC2_DEFAULT_GF_POLY);
    expect_true("default 64k ctx", ctx != NULL);
    if (!ctx) return;

    uint8_t *orig = malloc(block_size);
    uint8_t *work = malloc(block_size);
    uint8_t ecc[16 * 8];
    fill_random(orig, block_size);
    uint64_t hash = ecc2_xxh3_64bits(orig, block_size);
    ecc2_bch_encode_block(ctx, orig, K, ecc);

    /* Contiguous 16-byte burst where each byte has 4 flipped bits (= 64 consecutive bits!) */
    memcpy(work, orig, block_size);
    for (size_t i = 12345; i < 12345 + 16; i++) {
        work[i] ^= 0x5au; /* 4 bits set */
    }
    ecc2_decode_result res;
    int rc = ecc2_bch_decode_block(ctx, work, K, ecc, &hash, &res);
    expect_true("64k 16-byte (64-bit) burst repaired",
                rc == 0 && res.data_bits_fixed == 64u && memcmp(work, orig, block_size) == 0);

    /* Contiguous 64-byte burst with 1 bit flipped per byte (= 64 bits spread across 16 subs) */
    memcpy(work, orig, block_size);
    for (size_t i = 30000; i < 30000 + 64; i++) {
        work[i] ^= (uint8_t)(1u << (i & 7u));
    }
    rc = ecc2_bch_decode_block(ctx, work, K, ecc, &hash, &res);
    expect_true("64k 64-byte single-bit-per-byte burst repaired",
                rc == 0 && res.data_bits_fixed == 64u && memcmp(work, orig, block_size) == 0);

    /* High-durability config: -s 64k -c 128 => K = 16, t_sub = 8:
       16 CONSECUTIVE BYTES completely wiped/inverted (128 bits = all 8 bits of 16 bytes)! */
    ecc2_bch_destroy(ctx);
    ctx = ecc2_bch_create(8u, ECC2_DEFAULT_GF_POLY);
    uint8_t ecc128[16 * 16];
    ecc2_bch_encode_block(ctx, orig, K, ecc128);
    memcpy(work, orig, block_size);
    for (size_t i = 20000; i < 20000 + 16; i++) {
        work[i] ^= 0xffu; /* ALL 8 bits inverted in 16 consecutive bytes! */
    }
    rc = ecc2_bch_decode_block(ctx, work, K, ecc128, &hash, &res);
    expect_true("64k -c 128 total 16-byte wipe (128 bits) repaired",
                rc == 0 && res.data_bits_fixed == 128u && memcmp(work, orig, block_size) == 0);

    free(orig);
    free(work);
    ecc2_bch_destroy(ctx);
}

static void test_invalid_poly_rejected(void) {
    /* 0x1002b is NOT primitive over GF(2^16) */
    expect_true("non-primitive poly rejected", ecc2_bch_create(4, 0x1002b) == NULL);
    expect_true("t_sub==0 rejected", ecc2_bch_create(0, ECC2_DEFAULT_GF_POLY) == NULL);
    expect_true("t_sub>MAX rejected",
                ecc2_bch_create(ECC2_MAX_T_SUB + 1u, ECC2_DEFAULT_GF_POLY) == NULL);
}

int main(void) {
    test_invalid_poly_rejected();

    /* Exercise every encoder code path:
     * L64 == 1 (t_sub = 1, 2, 4), L64 == 2 (t_sub = 8),
     * general slice4 (t_sub = 16, 32), byte-table fallback (t_sub = 68) */
    test_config(1, 1);
    test_config(1, 4);
    test_config(1, 16);  /* spec example: -s 4096 -c 16 */
    test_config(4, 2);
    test_config(16, 4);  /* spec default: -s 64k -c 64 */
    test_config(16, 8);  /* spec high-durability: -s 64k -c 128 */
    test_config(2, 32);
    test_config(1, 68);  /* exercises byte-table fallback (L64 = 17 > 16) */

    test_interleaved_burst_64k();

    return failures == 0 ? 0 : 1;
}

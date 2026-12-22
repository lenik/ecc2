/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Clean-room C99 implementation of the published XXH3 64-bit hash algorithm
 * (xxHash v0.8.x specification, seed = 0).
 */

#include "xxh3.h"

#include <string.h>

#define XXH_PRIME32_1 0x9E3779B1U
#define XXH_PRIME32_2 0x85EBCA77U
#define XXH_PRIME32_3 0xC2B2AE3DU

#define XXH_PRIME64_1 0x9E3779B185EBCA87ULL
#define XXH_PRIME64_2 0xC2B2AE3D27D4EB4FULL
#define XXH_PRIME64_3 0x165667B19E3779F9ULL
#define XXH_PRIME64_4 0x85EBCA77C2B2AE63ULL
#define XXH_PRIME64_5 0x27D4EB2F165667C5ULL

#define XXH_PRIME_MX1 0x165667919E3779F9ULL
#define XXH_PRIME_MX2 0x9FB21C651E98DF25ULL

#define XXH3_SECRET_DEFAULT_SIZE 192
#define XXH3_STRIPE_LEN          64
#define XXH3_ACC_NB              8
#define XXH3_SECRET_CONSUME_RATE 8
#define XXH3_SECRET_LASTACC_START 7
#define XXH3_SECRET_MERGEACCS_START 11
#define XXH3_MIDSIZE_MAX         240
#define XXH3_MIDSIZE_STARTOFFSET 3
#define XXH3_MIDSIZE_LASTOFFSET  17

static const uint8_t xxh3_kSecret[XXH3_SECRET_DEFAULT_SIZE] = {
    0xb8, 0xfe, 0x6c, 0x39, 0x23, 0xa4, 0x4b, 0xbe, 0x7c, 0x01, 0x81, 0x2c, 0xf7, 0x21, 0xad, 0x1c,
    0xde, 0xd4, 0x6d, 0xe9, 0x83, 0x90, 0x97, 0xdb, 0x72, 0x40, 0xa4, 0xa4, 0xb7, 0xb3, 0x67, 0x1f,
    0xcb, 0x79, 0xe6, 0x4e, 0xcc, 0xc0, 0xe5, 0x78, 0x82, 0x5a, 0xd0, 0x7d, 0xcc, 0xff, 0x72, 0x21,
    0xb8, 0x08, 0x46, 0x74, 0xf7, 0x43, 0x24, 0x8e, 0xe0, 0x35, 0x90, 0xe6, 0x81, 0x3a, 0x26, 0x4c,
    0x3c, 0x28, 0x52, 0xbb, 0x91, 0xc3, 0x00, 0xcb, 0x88, 0xd0, 0x65, 0x8b, 0x1b, 0x53, 0x2e, 0xa3,
    0x71, 0x64, 0x48, 0x97, 0xa2, 0x0d, 0xf9, 0x4e, 0x38, 0x19, 0xef, 0x46, 0xa9, 0xde, 0xac, 0xd8,
    0xa8, 0xfa, 0x76, 0x3f, 0xe3, 0x9c, 0x34, 0x3f, 0xf9, 0xdc, 0xbb, 0xc7, 0xc7, 0x0b, 0x4f, 0x1d,
    0x8a, 0x51, 0xe0, 0x4b, 0xcd, 0xb4, 0x59, 0x31, 0xc8, 0x9f, 0x7e, 0xc9, 0xd9, 0x78, 0x73, 0x64,
    0xea, 0xc5, 0xac, 0x83, 0x34, 0xd3, 0xeb, 0xc3, 0xc5, 0x81, 0xa0, 0xff, 0xfa, 0x13, 0x63, 0xeb,
    0x17, 0x0d, 0xdd, 0x51, 0xb7, 0xf0, 0xda, 0x49, 0xd3, 0x16, 0x55, 0x26, 0x29, 0xd4, 0x68, 0x9e,
    0x2b, 0x16, 0xbe, 0x58, 0x7d, 0x47, 0xa1, 0xfc, 0x8f, 0xf8, 0xb8, 0xd1, 0x7a, 0xd0, 0x31, 0xce,
    0x45, 0xcb, 0x3a, 0x8f, 0x95, 0x16, 0x04, 0x28, 0xaf, 0xd7, 0xfb, 0xca, 0xbb, 0x4b, 0x40, 0x7e,
};

static inline uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline uint64_t read_le64(const uint8_t *p) {
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) |
           ((uint64_t)p[3] << 24) | ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

static inline uint64_t bswap64(uint64_t x) {
    return ((x & 0x00000000000000FFULL) << 56) | ((x & 0x000000000000FF00ULL) << 40) |
           ((x & 0x0000000000FF0000ULL) << 24) | ((x & 0x00000000FF000000ULL) << 8) |
           ((x & 0x000000FF00000000ULL) >> 8) | ((x & 0x0000FF0000000000ULL) >> 24) |
           ((x & 0x00FF000000000000ULL) >> 40) | ((x & 0xFF00000000000000ULL) >> 56);
}

static inline uint64_t rotl64(uint64_t x, unsigned r) {
    return (x << r) | (x >> (64 - r));
}

static inline uint64_t xxh_mult32to64(uint64_t a, uint64_t b) {
    return (uint64_t)(uint32_t)a * (uint64_t)(uint32_t)b;
}

static inline uint64_t xxh_mul128_fold64(uint64_t lhs, uint64_t rhs) {
#if defined(__SIZEOF_INT128__)
    __extension__ unsigned __int128 prod = (unsigned __int128)lhs * (unsigned __int128)rhs;
    return (uint64_t)prod ^ (uint64_t)(prod >> 64);
#else
    uint64_t lo_lo = xxh_mult32to64(lhs & 0xFFFFFFFFULL, rhs & 0xFFFFFFFFULL);
    uint64_t hi_lo = xxh_mult32to64(lhs >> 32, rhs & 0xFFFFFFFFULL);
    uint64_t lo_hi = xxh_mult32to64(lhs & 0xFFFFFFFFULL, rhs >> 32);
    uint64_t hi_hi = xxh_mult32to64(lhs >> 32, rhs >> 32);

    uint64_t cross = (lo_lo >> 32) + (hi_lo & 0xFFFFFFFFULL) + lo_hi;
    uint64_t upper = (hi_lo >> 32) + (cross >> 32) + hi_hi;
    uint64_t lower = (cross << 32) | (lo_lo & 0xFFFFFFFFULL);
    return lower ^ upper;
#endif
}

static inline uint64_t xxh_xorshift64(uint64_t v64, int shift) {
    return v64 ^ (v64 >> shift);
}

static inline uint64_t xxh64_avalanche(uint64_t h) {
    h ^= h >> 33;
    h *= XXH_PRIME64_2;
    h ^= h >> 29;
    h *= XXH_PRIME64_3;
    h ^= h >> 32;
    return h;
}

static inline uint64_t xxh3_avalanche(uint64_t h) {
    h = xxh_xorshift64(h, 37);
    h *= XXH_PRIME_MX1;
    h = xxh_xorshift64(h, 32);
    return h;
}

static inline uint64_t xxh3_rrmxmx(uint64_t h, uint64_t len) {
    h ^= rotl64(h, 49) ^ rotl64(h, 24);
    h *= XXH_PRIME_MX2;
    h ^= (h >> 35) + len;
    h *= XXH_PRIME_MX2;
    return xxh_xorshift64(h, 28);
}

static inline uint64_t xxh3_mix16B(const uint8_t *input, const uint8_t *secret) {
    uint64_t input_lo = read_le64(input);
    uint64_t input_hi = read_le64(input + 8);
    return xxh_mul128_fold64(input_lo ^ read_le64(secret), input_hi ^ read_le64(secret + 8));
}

static uint64_t xxh3_len_1to3(const uint8_t *input, size_t len, const uint8_t *secret) {
    uint8_t c1 = input[0];
    uint8_t c2 = input[len >> 1];
    uint8_t c3 = input[len - 1];
    uint32_t combined = ((uint32_t)c1 << 16) | ((uint32_t)c2 << 24) | ((uint32_t)c3 << 0) |
                        ((uint32_t)len << 8);
    uint64_t bitflip = (uint64_t)(read_le32(secret) ^ read_le32(secret + 4));
    uint64_t keyed = (uint64_t)combined ^ bitflip;
    return xxh64_avalanche(keyed);
}

static uint64_t xxh3_len_4to8(const uint8_t *input, size_t len, const uint8_t *secret) {
    uint32_t input1 = read_le32(input);
    uint32_t input2 = read_le32(input + len - 4);
    uint64_t bitflip = read_le64(secret + 8) ^ read_le64(secret + 16);
    uint64_t input64 = (uint64_t)input2 + ((uint64_t)input1 << 32);
    uint64_t keyed = input64 ^ bitflip;
    return xxh3_rrmxmx(keyed, (uint64_t)len);
}

static uint64_t xxh3_len_9to16(const uint8_t *input, size_t len, const uint8_t *secret) {
    uint64_t bitflip1 = read_le64(secret + 24) ^ read_le64(secret + 32);
    uint64_t bitflip2 = read_le64(secret + 40) ^ read_le64(secret + 48);
    uint64_t input_lo = read_le64(input) ^ bitflip1;
    uint64_t input_hi = read_le64(input + len - 8) ^ bitflip2;
    uint64_t acc = (uint64_t)len + bswap64(input_lo) + input_hi +
                   xxh_mul128_fold64(input_lo, input_hi);
    return xxh3_avalanche(acc);
}

static uint64_t xxh3_len_0to16(const uint8_t *input, size_t len, const uint8_t *secret) {
    if (len > 8) {
        return xxh3_len_9to16(input, len, secret);
    }
    if (len >= 4) {
        return xxh3_len_4to8(input, len, secret);
    }
    if (len > 0) {
        return xxh3_len_1to3(input, len, secret);
    }
    return xxh64_avalanche(read_le64(secret + 56) ^ read_le64(secret + 64));
}

static uint64_t xxh3_len_17to128(const uint8_t *input, size_t len, const uint8_t *secret) {
    uint64_t acc = (uint64_t)len * XXH_PRIME64_1;
    if (len > 32) {
        if (len > 64) {
            if (len > 96) {
                acc += xxh3_mix16B(input + 48, secret + 96);
                acc += xxh3_mix16B(input + len - 64, secret + 112);
            }
            acc += xxh3_mix16B(input + 32, secret + 64);
            acc += xxh3_mix16B(input + len - 48, secret + 80);
        }
        acc += xxh3_mix16B(input + 16, secret + 32);
        acc += xxh3_mix16B(input + len - 32, secret + 48);
    }
    acc += xxh3_mix16B(input + 0, secret + 0);
    acc += xxh3_mix16B(input + len - 16, secret + 16);
    return xxh3_avalanche(acc);
}

static uint64_t xxh3_len_129to240(const uint8_t *input, size_t len, const uint8_t *secret) {
    uint64_t acc = (uint64_t)len * XXH_PRIME64_1;
    size_t nb_rounds = len / 16;
    for (size_t i = 0; i < 8; i++) {
        acc += xxh3_mix16B(input + 16 * i, secret + 16 * i);
    }
    acc = xxh3_avalanche(acc);
    for (size_t i = 8; i < nb_rounds; i++) {
        acc += xxh3_mix16B(input + 16 * i,
                           secret + 16 * (i - 8) + XXH3_MIDSIZE_STARTOFFSET);
    }
    acc += xxh3_mix16B(input + len - 16,
                       secret + XXH3_SECRET_DEFAULT_SIZE - XXH3_MIDSIZE_LASTOFFSET - 56);
    return xxh3_avalanche(acc);
}

static inline void xxh3_accumulate_512(uint64_t *acc, const uint8_t *input,
                                       const uint8_t *secret) {
    for (size_t i = 0; i < XXH3_ACC_NB; i++) {
        uint64_t data_val = read_le64(input + 8 * i);
        uint64_t data_key = data_val ^ read_le64(secret + 8 * i);
        acc[i ^ 1] += data_val;
        acc[i] += xxh_mult32to64(data_key & 0xFFFFFFFFULL, data_key >> 32);
    }
}

static inline void xxh3_scramble_acc(uint64_t *acc, const uint8_t *secret) {
    for (size_t i = 0; i < XXH3_ACC_NB; i++) {
        uint64_t key64 = read_le64(secret + 8 * i);
        uint64_t acc64 = acc[i];
        acc64 = xxh_xorshift64(acc64, 47);
        acc64 ^= key64;
        acc64 *= XXH_PRIME32_1;
        acc[i] = acc64;
    }
}

static inline uint64_t xxh3_mix2accs(const uint64_t *acc, const uint8_t *secret) {
    return xxh_mul128_fold64(acc[0] ^ read_le64(secret), acc[1] ^ read_le64(secret + 8));
}

static uint64_t xxh3_merge_accs(const uint64_t *acc, const uint8_t *secret, uint64_t start) {
    uint64_t result = start;
    for (size_t i = 0; i < 4; i++) {
        result += xxh3_mix2accs(acc + 2 * i, secret + 16 * i);
    }
    return xxh3_avalanche(result);
}

static uint64_t xxh3_hash_long(const uint8_t *input, size_t len, const uint8_t *secret) {
    uint64_t acc[XXH3_ACC_NB] = {
        XXH_PRIME32_3, XXH_PRIME64_1, XXH_PRIME64_2, XXH_PRIME64_3,
        XXH_PRIME64_4, XXH_PRIME32_2, XXH_PRIME64_5, XXH_PRIME32_1,
    };

    const size_t nb_stripes_per_block =
        (XXH3_SECRET_DEFAULT_SIZE - XXH3_STRIPE_LEN) / XXH3_SECRET_CONSUME_RATE;
    const size_t block_len = XXH3_STRIPE_LEN * nb_stripes_per_block; /* 1024 */
    const size_t nb_blocks = (len - 1) / block_len;

    for (size_t n = 0; n < nb_blocks; n++) {
        const uint8_t *blk = input + n * block_len;
        for (size_t s = 0; s < nb_stripes_per_block; s++) {
            xxh3_accumulate_512(acc, blk + s * XXH3_STRIPE_LEN,
                                secret + s * XXH3_SECRET_CONSUME_RATE);
        }
        xxh3_scramble_acc(acc, secret + XXH3_SECRET_DEFAULT_SIZE - XXH3_STRIPE_LEN);
    }

    const size_t nb_stripes = ((len - 1) - (block_len * nb_blocks)) / XXH3_STRIPE_LEN;
    const uint8_t *tail_blk = input + nb_blocks * block_len;
    for (size_t s = 0; s < nb_stripes; s++) {
        xxh3_accumulate_512(acc, tail_blk + s * XXH3_STRIPE_LEN,
                            secret + s * XXH3_SECRET_CONSUME_RATE);
    }

    xxh3_accumulate_512(acc, input + len - XXH3_STRIPE_LEN,
                        secret + XXH3_SECRET_DEFAULT_SIZE - XXH3_STRIPE_LEN -
                            XXH3_SECRET_LASTACC_START);

    return xxh3_merge_accs(acc, secret + XXH3_SECRET_MERGEACCS_START,
                           (uint64_t)len * XXH_PRIME64_1);
}

uint64_t ecc2_xxh3_64bits(const void *data, size_t len) {
    const uint8_t *input = (const uint8_t *)data;
    if (len <= 16) {
        return xxh3_len_0to16(input, len, xxh3_kSecret);
    }
    if (len <= 128) {
        return xxh3_len_17to128(input, len, xxh3_kSecret);
    }
    if (len <= XXH3_MIDSIZE_MAX) {
        return xxh3_len_129to240(input, len, xxh3_kSecret);
    }
    return xxh3_hash_long(input, len, xxh3_kSecret);
}

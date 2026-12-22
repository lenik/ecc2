/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Byte-interleaved binary BCH codec over GF(2^16) for 4096-byte atomic
 * physical sub-blocks.
 */

#include "bch.h"
#include "xxh3.h"

#include <stdlib.h>
#include <string.h>

#define BCH_SLICE4_MAX_U64S 16u

struct ecc2_bch_ctx {
    uint32_t t_sub;
    uint32_t gf_poly;
    uint32_t ecc_bits;      /* degree of generator polynomial g(x) */
    uint32_t ecc_bytes_sub; /* 2 * t_sub bytes stored per sub-block */
    uint32_t ecc_u64s;      /* (ecc_bits + 63) / 64 */
    uint32_t pad64;         /* 64 * ecc_u64s - ecc_bits */
    int use_slice4;         /* 1 if 4-byte slicing tables allocated, else 1-byte */

    /* GF(2^16) log / antilog tables (256 KiB total, shared read-only) */
    uint16_t *alpha_to; /* [ECC2_GF_N + 1] */
    uint16_t *index_of; /* [ECC2_GF_N + 1], index_of[0] = ECC2_GF_N */

    /*
     * Encoding lookup tables:
     * When use_slice4 == 1: 4 tables of 256 entries, each entry ecc_u64s words.
     *   tab[k * 256 * ecc_u64s + b * ecc_u64s + w], k in 0..3.
     * When use_slice4 == 0: 1 table (k == 0) of 256 entries.
     */
    uint64_t *enc_tab;
};

static inline uint16_t gf_mul(const ecc2_bch_ctx *ctx, uint16_t a, uint16_t b) {
    if (a == 0 || b == 0) {
        return 0;
    }
    uint32_t s = (uint32_t)ctx->index_of[a] + (uint32_t)ctx->index_of[b];
    if (s >= ECC2_GF_N) {
        s -= ECC2_GF_N;
    }
    return ctx->alpha_to[s];
}

static inline uint16_t gf_div(const ecc2_bch_ctx *ctx, uint16_t a, uint16_t b) {
    if (a == 0) {
        return 0;
    }
    uint32_t s = (uint32_t)ctx->index_of[a] + ECC2_GF_N - (uint32_t)ctx->index_of[b];
    if (s >= ECC2_GF_N) {
        s -= ECC2_GF_N;
    }
    return ctx->alpha_to[s];
}

static int build_gf_tables(ecc2_bch_ctx *ctx, uint32_t poly) {
    if ((poly >> ECC2_GF_M) != 1u || (poly & 1u) == 0u) {
        return -1;
    }

    ctx->alpha_to = malloc((ECC2_GF_N + 1u) * sizeof(uint16_t));
    ctx->index_of = malloc((ECC2_GF_N + 1u) * sizeof(uint16_t));
    if (!ctx->alpha_to || !ctx->index_of) {
        return -1;
    }

    for (uint32_t i = 0; i <= ECC2_GF_N; i++) {
        ctx->index_of[i] = (uint16_t)ECC2_GF_N;
    }

    uint32_t x = 1u;
    for (uint32_t i = 0; i < ECC2_GF_N; i++) {
        if (ctx->index_of[x] != (uint16_t)ECC2_GF_N) {
            return -1; /* polynomial is not primitive */
        }
        ctx->alpha_to[i] = (uint16_t)x;
        ctx->index_of[x] = (uint16_t)i;
        x <<= 1;
        if (x & (1u << ECC2_GF_M)) {
            x ^= poly;
        }
    }
    if (x != 1u) {
        return -1; /* order is not 2^16 - 1 */
    }
    ctx->alpha_to[ECC2_GF_N] = 0;
    return 0;
}

static void lfsr_step_bit(uint64_t *rem, const uint64_t *g_low, uint32_t L64, uint64_t bit) {
    uint64_t top = (rem[0] >> 63) ^ bit;
    for (uint32_t w = 0; w + 1 < L64; w++) {
        rem[w] = (rem[w] << 1) | (rem[w + 1] >> 63);
    }
    rem[L64 - 1] <<= 1;
    if (top) {
        for (uint32_t w = 0; w < L64; w++) {
            rem[w] ^= g_low[w];
        }
    }
}

static int build_generator_and_tables(ecc2_bch_ctx *ctx) {
    uint32_t t = ctx->t_sub;
    uint32_t max_deg = ECC2_GF_M * t;

    uint8_t *visited = calloc(ECC2_GF_N, 1);
    uint8_t *g = calloc(max_deg + 1u, 1);
    uint8_t *g_tmp = calloc(max_deg + 1u, 1);
    if (!visited || !g || !g_tmp) {
        free(visited);
        free(g);
        free(g_tmp);
        return -1;
    }

    g[0] = 1;
    uint32_t deg = 0;

    uint16_t m_poly[ECC2_GF_M + 1u];
    uint16_t coset[ECC2_GF_M];

    for (uint32_t i = 1; i <= 2u * t - 1u; i += 2u) {
        if (visited[i]) {
            continue;
        }

        /* Collect cyclotomic coset of i modulo 2^16 - 1 */
        uint32_t c_len = 0;
        uint32_t e = i;
        do {
            visited[e] = 1;
            coset[c_len++] = ctx->alpha_to[e];
            e = (e << 1);
            if (e >= ECC2_GF_N) {
                e -= ECC2_GF_N;
            }
        } while (e != i && c_len < ECC2_GF_M);

        /* Build minimal polynomial prod (x + root) over GF(2^16) */
        memset(m_poly, 0, sizeof(m_poly));
        m_poly[0] = 1;
        for (uint32_t r = 0; r < c_len; r++) {
            uint16_t root = coset[r];
            for (uint32_t k = r + 1u; k >= 1u; k--) {
                m_poly[k] = m_poly[k - 1u] ^ gf_mul(ctx, m_poly[k], root);
            }
            m_poly[0] = gf_mul(ctx, m_poly[0], root);
        }

        /* Multiply g(x) by m_poly(x) over GF(2) */
        memset(g_tmp, 0, (deg + c_len + 1u) * sizeof(uint8_t));
        for (uint32_t a = 0; a <= deg; a++) {
            if (!g[a]) {
                continue;
            }
            for (uint32_t b = 0; b <= c_len; b++) {
                if (m_poly[b] & 1u) {
                    g_tmp[a + b] ^= 1u;
                }
            }
        }
        deg += c_len;
        memcpy(g, g_tmp, (deg + 1u) * sizeof(uint8_t));
    }

    free(visited);
    free(g_tmp);

    if (deg == 0 || deg > max_deg || ECC2_SUBBLOCK_BITS + deg > ECC2_GF_N) {
        free(g);
        return -1;
    }

    ctx->ecc_bits = deg;
    ctx->ecc_bytes_sub = 2u * t;
    ctx->ecc_u64s = (deg + 63u) / 64u;
    ctx->pad64 = 64u * ctx->ecc_u64s - deg;
    ctx->use_slice4 = (ctx->ecc_u64s <= BCH_SLICE4_MAX_U64S) ? 1 : 0;

    uint32_t L64 = ctx->ecc_u64s;
    uint64_t *g_low = calloc(L64, sizeof(uint64_t));
    if (!g_low) {
        free(g);
        return -1;
    }

    /* Pack g[deg-1 .. 0] MSB-first into g_low[0 .. L64-1] */
    for (uint32_t k = 0; k < deg; k++) {
        if (g[deg - 1u - k]) {
            g_low[k >> 6] |= (uint64_t)1u << (63u - (k & 63u));
        }
    }
    free(g);

    uint32_t n_tabs = ctx->use_slice4 ? 4u : 1u;
    ctx->enc_tab = calloc((size_t)n_tabs * 256u * L64, sizeof(uint64_t));
    if (!ctx->enc_tab) {
        free(g_low);
        return -1;
    }

    /* Table 0: remainder of (b(x) * x^deg mod g(x)) * x^pad64 */
    for (uint32_t b = 0; b < 256u; b++) {
        uint64_t *dst = ctx->enc_tab + (size_t)b * L64;
        for (int bit = 7; bit >= 0; bit--) {
            lfsr_step_bit(dst, g_low, L64, (uint64_t)((b >> bit) & 1u));
        }
    }

    /* Tables 1..3: step previous table by 8 zero bits */
    for (uint32_t k = 1; k < n_tabs; k++) {
        for (uint32_t b = 0; b < 256u; b++) {
            const uint64_t *prev = ctx->enc_tab + ((size_t)(k - 1u) * 256u + b) * L64;
            uint64_t *dst = ctx->enc_tab + ((size_t)k * 256u + b) * L64;
            memcpy(dst, prev, L64 * sizeof(uint64_t));
            for (int z = 0; z < 8; z++) {
                lfsr_step_bit(dst, g_low, L64, 0);
            }
        }
    }

    free(g_low);
    return 0;
}

ecc2_bch_ctx *ecc2_bch_create(uint32_t t_sub, uint32_t gf_poly) {
    if (t_sub == 0 || t_sub > ECC2_MAX_T_SUB) {
        return NULL;
    }
    if (gf_poly == 0) {
        gf_poly = ECC2_DEFAULT_GF_POLY;
    }

    ecc2_bch_ctx *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        return NULL;
    }
    ctx->t_sub = t_sub;
    ctx->gf_poly = gf_poly;

    if (build_gf_tables(ctx, gf_poly) != 0 || build_generator_and_tables(ctx) != 0) {
        ecc2_bch_destroy(ctx);
        return NULL;
    }
    return ctx;
}

void ecc2_bch_destroy(ecc2_bch_ctx *ctx) {
    if (!ctx) {
        return;
    }
    free(ctx->alpha_to);
    free(ctx->index_of);
    free(ctx->enc_tab);
    free(ctx);
}

uint32_t ecc2_bch_t_sub(const ecc2_bch_ctx *ctx) {
    return ctx->t_sub;
}

uint32_t ecc2_bch_ecc_bits(const ecc2_bch_ctx *ctx) {
    return ctx->ecc_bits;
}

uint32_t ecc2_bch_ecc_bytes_sub(const ecc2_bch_ctx *ctx) {
    return ctx->ecc_bytes_sub;
}

uint32_t ecc2_bch_gf_poly(const ecc2_bch_ctx *ctx) {
    return ctx->gf_poly;
}

/*
 * Pack remainder words r[0..L64-1] (MSB-first, low pad64 bits are 0) into
 * big-endian ECC parity bytes ecc_out[0 .. ecc_bytes_sub - 1].
 */
static inline void pack_ecc_bytes(const uint64_t *r, uint32_t ecc_bytes_sub, uint32_t ecc_bits,
                                  uint8_t *ecc_out) {
    uint32_t used_bytes = (ecc_bits + 7u) / 8u;
    for (uint32_t i = 0; i < used_bytes; i++) {
        ecc_out[i] = (uint8_t)(r[i >> 3] >> (56u - 8u * (i & 7u)));
    }
    for (uint32_t i = used_bytes; i < ecc_bytes_sub; i++) {
        ecc_out[i] = 0;
    }
}

/*
 * Fast path for L64 == 1 (t_sub <= 4, including default -s 64k -c 64).
 * Uses 32-bit word-parallel slicing-by-4 into a single uint64_t per sub-block.
 */
static void encode_block_u64x1(const ecc2_bch_ctx *ctx, const uint8_t *block, uint32_t K,
                               uint8_t *ecc_out) {
    const uint64_t *t0 = ctx->enc_tab + 0u * 256u;
    const uint64_t *t1 = ctx->enc_tab + 1u * 256u;
    const uint64_t *t2 = ctx->enc_tab + 2u * 256u;
    const uint64_t *t3 = ctx->enc_tab + 3u * 256u;

    uint64_t rem_stack[64];
    uint64_t *rem = (K <= 64u) ? rem_stack : calloc(K, sizeof(uint64_t));
    if (!rem) {
        return;
    }
    if (K <= 64u) {
        memset(rem, 0, K * sizeof(uint64_t));
    }

    if (K == 1u) {
        uint64_t r = 0;
        for (uint32_t q = 0; q < ECC2_SUBBLOCK_SIZE; q += 4u) {
            const uint8_t *p = block + q;
            uint32_t w = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
            uint32_t u = (uint32_t)(r >> 32) ^ w;
            r = (r << 32) ^ t3[u >> 24] ^ t2[(u >> 16) & 0xffu] ^ t1[(u >> 8) & 0xffu] ^
                t0[u & 0xffu];
        }
        rem[0] = r;
    } else {
        const size_t stride1 = K;
        const size_t stride2 = (size_t)K * 2u;
        const size_t stride3 = (size_t)K * 3u;
        const size_t stride4 = (size_t)K * 4u;
        const uint8_t *p = block;

        for (uint32_t q = 0; q < ECC2_SUBBLOCK_SIZE; q += 4u) {
            for (uint32_t s = 0; s < K; s++) {
                uint32_t w = ((uint32_t)p[s] << 24) | ((uint32_t)p[s + stride1] << 16) |
                             ((uint32_t)p[s + stride2] << 8) | (uint32_t)p[s + stride3];
                uint64_t r = rem[s];
                uint32_t u = (uint32_t)(r >> 32) ^ w;
                rem[s] = (r << 32) ^ t3[u >> 24] ^ t2[(u >> 16) & 0xffu] ^ t1[(u >> 8) & 0xffu] ^
                         t0[u & 0xffu];
            }
            p += stride4;
        }
    }

    uint32_t eb = ctx->ecc_bytes_sub;
    uint32_t ebits = ctx->ecc_bits;
    for (uint32_t s = 0; s < K; s++) {
        pack_ecc_bytes(&rem[s], eb, ebits, ecc_out + (size_t)s * eb);
    }

    if (rem != rem_stack) {
        free(rem);
    }
}

/*
 * Fast path for L64 == 2 (t_sub = 5..8, including -s 64k -c 128).
 */
static void encode_block_u64x2(const ecc2_bch_ctx *ctx, const uint8_t *block, uint32_t K,
                               uint8_t *ecc_out) {
    const uint64_t *t0 = ctx->enc_tab + 0u * 256u * 2u;
    const uint64_t *t1 = ctx->enc_tab + 1u * 256u * 2u;
    const uint64_t *t2 = ctx->enc_tab + 2u * 256u * 2u;
    const uint64_t *t3 = ctx->enc_tab + 3u * 256u * 2u;

    uint64_t rem_stack[64 * 2];
    uint64_t *rem = (K <= 64u) ? rem_stack : calloc((size_t)K * 2u, sizeof(uint64_t));
    if (!rem) {
        return;
    }
    if (K <= 64u) {
        memset(rem, 0, (size_t)K * 2u * sizeof(uint64_t));
    }

    const size_t stride1 = K;
    const size_t stride2 = (size_t)K * 2u;
    const size_t stride3 = (size_t)K * 3u;
    const size_t stride4 = (size_t)K * 4u;
    const uint8_t *p = block;

    for (uint32_t q = 0; q < ECC2_SUBBLOCK_SIZE; q += 4u) {
        for (uint32_t s = 0; s < K; s++) {
            uint32_t w = ((uint32_t)p[s] << 24) | ((uint32_t)p[s + stride1] << 16) |
                         ((uint32_t)p[s + stride2] << 8) | (uint32_t)p[s + stride3];
            uint64_t r0 = rem[2u * s];
            uint64_t r1 = rem[2u * s + 1u];
            uint32_t u = (uint32_t)(r0 >> 32) ^ w;
            size_t i3 = (size_t)(u >> 24) * 2u;
            size_t i2 = (size_t)((u >> 16) & 0xffu) * 2u;
            size_t i1 = (size_t)((u >> 8) & 0xffu) * 2u;
            size_t i0 = (size_t)(u & 0xffu) * 2u;

            rem[2u * s] = ((r0 << 32) | (r1 >> 32)) ^ t3[i3] ^ t2[i2] ^ t1[i1] ^ t0[i0];
            rem[2u * s + 1u] = (r1 << 32) ^ t3[i3 + 1u] ^ t2[i2 + 1u] ^ t1[i1 + 1u] ^ t0[i0 + 1u];
        }
        p += stride4;
    }

    uint32_t eb = ctx->ecc_bytes_sub;
    uint32_t ebits = ctx->ecc_bits;
    for (uint32_t s = 0; s < K; s++) {
        pack_ecc_bytes(&rem[2u * s], eb, ebits, ecc_out + (size_t)s * eb);
    }

    if (rem != rem_stack) {
        free(rem);
    }
}

/*
 * General slicing-by-4 path for 3 <= L64 <= BCH_SLICE4_MAX_U64S.
 */
static void encode_block_slice4(const ecc2_bch_ctx *ctx, const uint8_t *block, uint32_t K,
                                uint8_t *ecc_out) {
    const uint32_t L64 = ctx->ecc_u64s;
    const uint64_t *t0 = ctx->enc_tab + (size_t)0u * 256u * L64;
    const uint64_t *t1 = ctx->enc_tab + (size_t)1u * 256u * L64;
    const uint64_t *t2 = ctx->enc_tab + (size_t)2u * 256u * L64;
    const uint64_t *t3 = ctx->enc_tab + (size_t)3u * 256u * L64;

    uint64_t *rem = calloc((size_t)K * L64, sizeof(uint64_t));
    if (!rem) {
        return;
    }

    const size_t stride1 = K;
    const size_t stride2 = (size_t)K * 2u;
    const size_t stride3 = (size_t)K * 3u;
    const size_t stride4 = (size_t)K * 4u;
    const uint8_t *p = block;

    for (uint32_t q = 0; q < ECC2_SUBBLOCK_SIZE; q += 4u) {
        for (uint32_t s = 0; s < K; s++) {
            uint64_t *r = rem + (size_t)s * L64;
            uint32_t w = ((uint32_t)p[s] << 24) | ((uint32_t)p[s + stride1] << 16) |
                         ((uint32_t)p[s + stride2] << 8) | (uint32_t)p[s + stride3];
            uint32_t u = (uint32_t)(r[0] >> 32) ^ w;
            const uint64_t *e3 = t3 + (size_t)(u >> 24) * L64;
            const uint64_t *e2 = t2 + (size_t)((u >> 16) & 0xffu) * L64;
            const uint64_t *e1 = t1 + (size_t)((u >> 8) & 0xffu) * L64;
            const uint64_t *e0 = t0 + (size_t)(u & 0xffu) * L64;

            for (uint32_t j = 0; j + 1u < L64; j++) {
                r[j] = ((r[j] << 32) | (r[j + 1u] >> 32)) ^ e3[j] ^ e2[j] ^ e1[j] ^ e0[j];
            }
            r[L64 - 1u] = (r[L64 - 1u] << 32) ^ e3[L64 - 1u] ^ e2[L64 - 1u] ^ e1[L64 - 1u] ^
                          e0[L64 - 1u];
        }
        p += stride4;
    }

    uint32_t eb = ctx->ecc_bytes_sub;
    uint32_t ebits = ctx->ecc_bits;
    for (uint32_t s = 0; s < K; s++) {
        pack_ecc_bytes(rem + (size_t)s * L64, eb, ebits, ecc_out + (size_t)s * eb);
    }

    free(rem);
}

/*
 * Byte-table fallback for very large t_sub (L64 > BCH_SLICE4_MAX_U64S).
 */
static void encode_block_byte(const ecc2_bch_ctx *ctx, const uint8_t *block, uint32_t K,
                              uint8_t *ecc_out) {
    const uint32_t L64 = ctx->ecc_u64s;
    const uint64_t *t0 = ctx->enc_tab;

    uint64_t *rem = calloc((size_t)K * L64, sizeof(uint64_t));
    if (!rem) {
        return;
    }

    const uint8_t *p = block;
    for (uint32_t q = 0; q < ECC2_SUBBLOCK_SIZE; q++) {
        for (uint32_t s = 0; s < K; s++) {
            uint64_t *r = rem + (size_t)s * L64;
            uint8_t u = (uint8_t)(r[0] >> 56) ^ p[s];
            const uint64_t *e0 = t0 + (size_t)u * L64;
            for (uint32_t j = 0; j + 1u < L64; j++) {
                r[j] = ((r[j] << 8) | (r[j + 1u] >> 56)) ^ e0[j];
            }
            r[L64 - 1u] = (r[L64 - 1u] << 8) ^ e0[L64 - 1u];
        }
        p += K;
    }

    uint32_t eb = ctx->ecc_bytes_sub;
    uint32_t ebits = ctx->ecc_bits;
    for (uint32_t s = 0; s < K; s++) {
        pack_ecc_bytes(rem + (size_t)s * L64, eb, ebits, ecc_out + (size_t)s * eb);
    }

    free(rem);
}

void ecc2_bch_encode_block(const ecc2_bch_ctx *ctx, const uint8_t *block, uint32_t num_subblocks,
                           uint8_t *ecc_out) {
    if (!ctx || !block || !ecc_out || num_subblocks == 0) {
        return;
    }
    if (ctx->use_slice4) {
        if (ctx->ecc_u64s == 1u) {
            encode_block_u64x1(ctx, block, num_subblocks, ecc_out);
        } else if (ctx->ecc_u64s == 2u) {
            encode_block_u64x2(ctx, block, num_subblocks, ecc_out);
        } else {
            encode_block_slice4(ctx, block, num_subblocks, ecc_out);
        }
    } else {
        encode_block_byte(ctx, block, num_subblocks, ecc_out);
    }
}

typedef struct bch_bit_flip {
    uint32_t byte_off;
    uint8_t mask;
} bch_bit_flip;

/*
 * Decode a single sub-block from its remainder difference delta_bytes[0 .. ecc_bytes_sub - 1].
 * Appends data bit flips to flips[*flip_count] and increments *parity_fixed for parity flips.
 * Returns 0 on success, -1 if uncorrectable.
 */
static int decode_subblock_delta(const ecc2_bch_ctx *ctx, const uint8_t *delta_bytes,
                                 uint32_t sub_idx, uint32_t K, bch_bit_flip *flips,
                                 uint32_t *flip_count, uint32_t *parity_fixed) {
    const uint32_t t = ctx->t_sub;
    const uint32_t d = ctx->ecc_bits;
    const uint32_t syn_len = 2u * t;
    const uint32_t poly_cap = 2u * t + 2u;

    /* Check unused padding bits in stored delta (must be zero for valid codeword) */
    uint32_t used_bytes = (d + 7u) / 8u;
    if ((d & 7u) != 0u) {
        uint8_t pad_mask = (uint8_t)((1u << (8u - (d & 7u))) - 1u);
        if (delta_bytes[used_bytes - 1u] & pad_mask) {
            return -1;
        }
    }
    for (uint32_t i = used_bytes; i < ctx->ecc_bytes_sub; i++) {
        if (delta_bytes[i] != 0) {
            return -1;
        }
    }

    uint16_t stack_buf[64 * 8 + 16];
    uint16_t *heap_buf = NULL;
    uint16_t *buf = stack_buf;

    /* Need: S[syn_len] + C[poly_cap] + B[poly_cap] + T[poly_cap] */
    size_t need = (size_t)syn_len + 3u * (size_t)poly_cap;
    if (need > sizeof(stack_buf) / sizeof(stack_buf[0])) {
        heap_buf = malloc(need * sizeof(uint16_t));
        if (!heap_buf) {
            return -1;
        }
        buf = heap_buf;
    }

    uint16_t *S = buf;
    uint16_t *C = S + syn_len;
    uint16_t *B = C + poly_cap;
    uint16_t *T = B + poly_cap;

    /* 1. Compute syndromes S[0..2t-1] where S[j-1] = Delta(alpha^j) */
    int any_nonzero = 0;
    for (uint32_t j = 1; j <= syn_len; j += 2u) {
        uint16_t aj = ctx->alpha_to[j];
        uint16_t val = 0;
        for (uint32_t k = 0; k < d; k++) {
            val = gf_mul(ctx, val, aj);
            if ((delta_bytes[k >> 3] >> (7u - (k & 7u))) & 1u) {
                val ^= 1u;
            }
        }
        S[j - 1u] = val;
        if (val != 0) {
            any_nonzero = 1;
        }
    }
    for (uint32_t j = 2; j <= syn_len; j += 2u) {
        uint16_t half = S[(j >> 1) - 1u];
        S[j - 1u] = gf_mul(ctx, half, half);
    }

    if (!any_nonzero) {
        /* Delta was non-zero yet all 2t syndromes are zero => uncorrectable! */
        free(heap_buf);
        return -1;
    }

    /* 2. Berlekamp-Massey algorithm */
    memset(C, 0, poly_cap * sizeof(uint16_t));
    memset(B, 0, poly_cap * sizeof(uint16_t));
    C[0] = 1;
    B[0] = 1;
    uint32_t L = 0;
    uint32_t deg_B = 0;
    uint32_t m_shift = 1;
    uint16_t b_disc = 1;

    for (uint32_t n = 0; n < syn_len; n++) {
        uint16_t disc = S[n];
        for (uint32_t i = 1; i <= L; i++) {
            if (C[i] != 0 && S[n - i] != 0) {
                disc ^= gf_mul(ctx, C[i], S[n - i]);
            }
        }
        if (disc == 0) {
            m_shift++;
        } else {
            memcpy(T, C, (L + 1u) * sizeof(uint16_t));
            uint16_t coef = gf_div(ctx, disc, b_disc);
            for (uint32_t i = 0; i <= deg_B; i++) {
                if (B[i] != 0 && i + m_shift < poly_cap) {
                    C[i + m_shift] ^= gf_mul(ctx, coef, B[i]);
                }
            }
            if (2u * L <= n) {
                uint32_t old_L = L;
                L = n + 1u - L;
                memcpy(B, T, (old_L + 1u) * sizeof(uint16_t));
                deg_B = old_L;
                b_disc = disc;
                m_shift = 1;
            } else {
                m_shift++;
            }
        }
    }

    if (L == 0 || L > t || C[L] == 0) {
        free(heap_buf);
        return -1;
    }

    /* 3. Log-domain Chien search over bit positions p in [0, 32768 + d - 1] */
    int32_t exp_stack[64];
    int32_t deg_stack[64];
    int32_t *exps = exp_stack;
    int32_t *degs = deg_stack;
    int32_t *chien_heap = NULL;
    if (L > 64u) {
        chien_heap = malloc((size_t)L * 2u * sizeof(int32_t));
        if (!chien_heap) {
            free(heap_buf);
            return -1;
        }
        exps = chien_heap;
        degs = chien_heap + L;
    }

    uint32_t nz = 0;
    for (uint32_t i = 1; i <= L; i++) {
        if (C[i] != 0) {
            exps[nz] = (int32_t)ctx->index_of[C[i]];
            degs[nz] = (int32_t)i;
            nz++;
        }
    }

    uint32_t err_pos_stack[64];
    uint32_t *err_pos = err_pos_stack;
    uint32_t *err_heap = NULL;
    if (L > 64u) {
        err_heap = malloc((size_t)L * sizeof(uint32_t));
        if (!err_heap) {
            free(chien_heap);
            free(heap_buf);
            return -1;
        }
        err_pos = err_heap;
    }

    const uint16_t *alpha_to = ctx->alpha_to;
    const uint32_t n_sub = ECC2_SUBBLOCK_BITS + d;
    uint32_t found = 0;

    for (uint32_t p = 0; p < n_sub; p++) {
        uint16_t sum = 1u;
        for (uint32_t k = 0; k < nz; k++) {
            sum ^= alpha_to[exps[k]];
            int32_t e = exps[k] - degs[k];
            if (e < 0) {
                e += (int32_t)ECC2_GF_N;
            }
            exps[k] = e;
        }
        if (sum == 0) {
            err_pos[found++] = p;
            if (found == L) {
                break;
            }
        }
    }

    int rc = 0;
    if (found != L) {
        rc = -1;
    } else {
        for (uint32_t i = 0; i < found; i++) {
            uint32_t p = err_pos[i];
            if (p >= d) {
                uint32_t j = (ECC2_SUBBLOCK_BITS - 1u) - (p - d);
                uint32_t q = j >> 3;
                uint8_t mask = (uint8_t)(1u << (7u - (j & 7u)));
                uint32_t idx = (*flip_count)++;
                flips[idx].byte_off = q * K + sub_idx;
                flips[idx].mask = mask;
            } else {
                (*parity_fixed)++;
            }
        }
    }

    free(err_heap);
    free(chien_heap);
    free(heap_buf);
    return rc;
}

int ecc2_bch_decode_block(const ecc2_bch_ctx *ctx, uint8_t *block, uint32_t num_subblocks,
                          const uint8_t *ecc_stored, const uint64_t *expected_xxh3,
                          ecc2_decode_result *result) {
    ecc2_decode_result local = {0, 0, 0, 0};

    if (!ctx || !block || !ecc_stored || num_subblocks == 0) {
        local.status = -1;
        if (result) {
            *result = local;
        }
        return -1;
    }

    const uint32_t eb = ctx->ecc_bytes_sub;
    const size_t total_ecc = (size_t)num_subblocks * eb;
    const size_t max_flips = (size_t)num_subblocks * ctx->t_sub;

    uint8_t ecc_stack[512];
    uint8_t *ecc_calc = (total_ecc <= sizeof(ecc_stack)) ? ecc_stack : malloc(total_ecc);
    uint8_t delta_stack[256];
    uint8_t *delta = (eb <= sizeof(delta_stack)) ? delta_stack : malloc(eb);
    bch_bit_flip flips_stack[256];
    bch_bit_flip *flips = (max_flips <= 256u) ? flips_stack : malloc(max_flips * sizeof(*flips));

    if (!ecc_calc || !delta || !flips) {
        if (ecc_calc != ecc_stack) free(ecc_calc);
        if (delta != delta_stack) free(delta);
        if (flips != flips_stack) free(flips);
        local.status = -1;
        if (result) {
            *result = local;
        }
        return -1;
    }

    ecc2_bch_encode_block(ctx, block, num_subblocks, ecc_calc);

    uint32_t flip_count = 0;
    uint32_t parity_fixed = 0;
    int rc = 0;

    for (uint32_t s = 0; s < num_subblocks; s++) {
        const uint8_t *c_ptr = ecc_calc + (size_t)s * eb;
        const uint8_t *r_ptr = ecc_stored + (size_t)s * eb;
        uint8_t diff = 0;
        for (uint32_t i = 0; i < eb; i++) {
            delta[i] = c_ptr[i] ^ r_ptr[i];
            diff |= delta[i];
        }
        if (diff == 0) {
            continue;
        }
        local.bad_subblocks++;
        if (decode_subblock_delta(ctx, delta, s, num_subblocks, flips, &flip_count,
                                  &parity_fixed) != 0) {
            rc = -1;
            break;
        }
    }

    if (rc == 0) {
        /* Apply all data flips */
        for (uint32_t i = 0; i < flip_count; i++) {
            block[flips[i].byte_off] ^= flips[i].mask;
        }

        /* Verify repaired block fingerprint if provided */
        if (expected_xxh3) {
            uint64_t got = ecc2_xxh3_64bits(block, (size_t)num_subblocks * ECC2_SUBBLOCK_SIZE);
            if (got != *expected_xxh3) {
                /* Roll back flips on miscorrection or corrupt fingerprint */
                for (uint32_t i = 0; i < flip_count; i++) {
                    block[flips[i].byte_off] ^= flips[i].mask;
                }
                rc = -1;
            }
        }
    }

    if (rc == 0) {
        local.status = 0;
        local.data_bits_fixed = flip_count;
        local.parity_bits_fixed = parity_fixed;
    } else {
        local.status = -1;
    }

    if (ecc_calc != ecc_stack) free(ecc_calc);
    if (delta != delta_stack) free(delta);
    if (flips != flips_stack) free(flips);

    if (result) {
        *result = local;
    }
    return rc;
}

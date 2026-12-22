/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef ECC2_BCH_H
#define ECC2_BCH_H

#include <stddef.h>
#include <stdint.h>

#define ECC2_SUBBLOCK_SIZE   4096u
#define ECC2_SUBBLOCK_BITS   (ECC2_SUBBLOCK_SIZE * 8u)
#define ECC2_GF_M            16u
#define ECC2_GF_N            65535u
#define ECC2_DEFAULT_GF_POLY 0x1100bu
#define ECC2_MAX_T_SUB       1024u

typedef struct ecc2_bch_ctx ecc2_bch_ctx;

/*
 * Decode status for a single logical block.
 */
typedef struct ecc2_decode_result {
    int status;              /* 0 = intact/repaired, -1 = uncorrectable */
    uint32_t data_bits_fixed;   /* bit flips repaired in data block */
    uint32_t parity_bits_fixed; /* bit flips detected in stored ECC parity */
    uint32_t bad_subblocks;     /* number of sub-blocks with non-zero syndrome */
} ecc2_decode_result;

/*
 * Initialize an immutable, thread-safe BCH codec context over GF(2^16)
 * for 4096-byte atomic sub-blocks with error correction capability t_sub.
 *
 * Returns NULL on invalid parameters or allocation failure.
 */
ecc2_bch_ctx *ecc2_bch_create(uint32_t t_sub, uint32_t gf_poly);

/*
 * Destroy a BCH codec context.
 */
void ecc2_bch_destroy(ecc2_bch_ctx *ctx);

/*
 * Query parameters of an initialized BCH context.
 */
uint32_t ecc2_bch_t_sub(const ecc2_bch_ctx *ctx);
uint32_t ecc2_bch_ecc_bits(const ecc2_bch_ctx *ctx);
uint32_t ecc2_bch_ecc_bytes_sub(const ecc2_bch_ctx *ctx);
uint32_t ecc2_bch_gf_poly(const ecc2_bch_ctx *ctx);

/*
 * Encode a byte-interleaved logical block of size (num_subblocks * 4096).
 * Byte i of block belongs to sub-block (i % num_subblocks).
 *
 * ecc_out must have capacity >= num_subblocks * (2 * t_sub) bytes.
 */
void ecc2_bch_encode_block(const ecc2_bch_ctx *ctx, const uint8_t *block,
                           uint32_t num_subblocks, uint8_t *ecc_out);

/*
 * Decode and repair a byte-interleaved logical block in place using its stored
 * ECC parity bytes. If any sub-block is uncorrectable, block is left unmodified
 * and result->status is set to -1.
 *
 * If expected_xxh3 != NULL, the repaired block is verified against *expected_xxh3;
 * on hash mismatch (miscorrection or corrupt fingerprint), block is reverted and
 * result->status is set to -1.
 *
 * Returns 0 on success (intact or repaired), -1 if unrepairable.
 */
int ecc2_bch_decode_block(const ecc2_bch_ctx *ctx, uint8_t *block,
                          uint32_t num_subblocks, const uint8_t *ecc_stored,
                          const uint64_t *expected_xxh3,
                          ecc2_decode_result *result);

#endif /* ECC2_BCH_H */

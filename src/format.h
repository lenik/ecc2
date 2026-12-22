/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef ECC2_FORMAT_H
#define ECC2_FORMAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define ECC2_FORMAT_VERSION       1u
#define ECC2_HEADER_FIXED_SIZE    64u
#define ECC2_MAX_BLOCK_SIZE       (64u * 1024u * 1024u) /* 64 MiB */
#define ECC2_MAX_FILENAME_LEN     4096u
#define ECC2_DEFAULT_BLOCK_SIZE   65536u
#define ECC2_DEFAULT_BIT_COUNT    64u
#define ECC2_FILE_EXT             ".ecc2"

typedef struct ecc2_header {
    uint16_t version;
    uint16_t flags;
    uint32_t subblock_size;
    uint32_t block_size;
    uint32_t bit_count;
    uint32_t gf_poly;
    uint32_t ecc_bytes_per_block;
    uint64_t file_size;
    uint64_t block_count;
    uint32_t filename_len;
    char *filename; /* heap-allocated NUL-terminated UTF-8 basename */
} ecc2_header;

/*
 * Validate header parameters (block_size, bit_count, file_size, block_count, etc.).
 * Returns 0 if valid, -1 with an optional human-readable error message in errbuf.
 */
int ecc2_validate_params(uint32_t block_size, uint32_t bit_count, char *errbuf, size_t errbuf_len);

/*
 * Compute derived sizes for a validated header.
 */
uint64_t ecc2_header_data_offset(const ecc2_header *hdr);
size_t ecc2_header_record_size(const ecc2_header *hdr);
uint64_t ecc2_header_expected_ecc2_size(const ecc2_header *hdr);

/*
 * Write header + aligned filename to an open FILE*.
 * Returns 0 on success, -1 on I/O or validation error.
 */
int ecc2_header_write(FILE *f, const ecc2_header *hdr);

/*
 * Read and verify header + filename from an open FILE*.
 * Also verifies header_hash and parameter consistency.
 * Caller must call ecc2_header_free(hdr) on success.
 * Returns 0 on success, -1 on error (with message in errbuf if non-NULL).
 */
int ecc2_header_read(FILE *f, ecc2_header *hdr, char *errbuf, size_t errbuf_len);

/*
 * Free heap fields inside hdr.
 */
void ecc2_header_free(ecc2_header *hdr);

/*
 * Quick check whether a file starts with the ECC2 magic bytes.
 */
int ecc2_file_has_magic(const char *path);

/*
 * Encode / decode little-endian uint64_t in a block record.
 */
void ecc2_put_le64(uint8_t *dst, uint64_t v);
uint64_t ecc2_get_le64(const uint8_t *src);

/*
 * Resolve the target data file path given the .ecc2 file path, header, and
 * optional user-supplied explicit target override.
 * Caller must free() the returned string.
 */
char *ecc2_resolve_target_path(const char *ecc2_path, const ecc2_header *hdr,
                               const char *explicit_target);

#endif /* ECC2_FORMAT_H */

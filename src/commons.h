/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef ECC2_COMMONS_H
#define ECC2_COMMONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/*
 * Parse a positive byte size string with optional k/m/g suffix
 * (case-insensitive, optional trailing b/ib, e.g. "4096", "64k", "1M", "64KiB").
 * Returns 0 on success, -1 on invalid input or overflow.
 */
int ecc2_parse_byte_size(const char *str, uint64_t *out);

/*
 * Parse a non-negative uint32_t integer string.
 * Returns 0 on success, -1 on invalid input or overflow.
 */
int ecc2_parse_u32(const char *str, uint32_t *out);

/*
 * Format a byte count into a human-readable string (e.g. "64 KiB", "1.50 GiB").
 * Returns buf.
 */
char *ecc2_format_bytes(uint64_t bytes, char *buf, size_t buf_size);

/*
 * Return pointer to the basename component within path (does not allocate).
 */
const char *ecc2_basename_ptr(const char *path);

/*
 * Allocate a new string concatenating a and b. Caller must free().
 */
char *ecc2_str_concat(const char *a, const char *b);

/*
 * Allocate a sibling path in the same directory as base_path with new_name.
 * Caller must free().
 */
char *ecc2_sibling_path(const char *base_path, const char *new_name);

/*
 * Return true if str ends with suffix.
 */
bool ecc2_has_suffix(const char *str, const char *suffix);

/*
 * Portable 64-bit file seek/tell/size helpers.
 */
int ecc2_fseek64(FILE *f, int64_t offset, int whence);
int64_t ecc2_ftell64(FILE *f);
int ecc2_file_size(const char *path, uint64_t *out_size);
bool ecc2_file_exists(const char *path);

/*
 * Copy basic permission mode bits from src_path to dst_path (best effort).
 */
void ecc2_copy_permissions(const char *src_path, const char *dst_path);

#endif /* ECC2_COMMONS_H */

/*
 * Copyright (C) 2026 Lenik <ecc2@bodz.net>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L

#include "commons.h"
#include "format.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void expect_eq_int(const char *name, int got, int want) {
    if (got != want) {
        fprintf(stderr, "FAIL %s: got %d want %d\n", name, got, want);
        failures++;
    }
}

static void expect_eq_u64(const char *name, uint64_t got, uint64_t want) {
    if (got != want) {
        fprintf(stderr, "FAIL %s: got %llu want %llu\n", name, (unsigned long long)got,
                (unsigned long long)want);
        failures++;
    }
}

static void expect_eq_str(const char *name, const char *got, const char *want) {
    if (strcmp(got, want) != 0) {
        fprintf(stderr, "FAIL %s: got '%s' want '%s'\n", name, got, want);
        failures++;
    }
}

int main(void) {
    uint64_t v = 0;

    expect_eq_int("parse 4096", ecc2_parse_byte_size("4096", &v), 0);
    expect_eq_u64("val 4096", v, 4096ULL);

    expect_eq_int("parse 64k", ecc2_parse_byte_size("64k", &v), 0);
    expect_eq_u64("val 64k", v, 65536ULL);

    expect_eq_int("parse 64KiB", ecc2_parse_byte_size("64KiB", &v), 0);
    expect_eq_u64("val 64KiB", v, 65536ULL);

    expect_eq_int("parse 1M", ecc2_parse_byte_size("1M", &v), 0);
    expect_eq_u64("val 1M", v, 1048576ULL);

    expect_eq_int("parse 2mB", ecc2_parse_byte_size("2mB", &v), 0);
    expect_eq_u64("val 2mB", v, 2097152ULL);

    expect_eq_int("parse bad negative", ecc2_parse_byte_size("-4k", &v), -1);
    expect_eq_int("parse bad suffix", ecc2_parse_byte_size("64x", &v), -1);
    expect_eq_int("parse empty", ecc2_parse_byte_size("", &v), -1);

    uint32_t u = 0;
    expect_eq_int("u32 0", ecc2_parse_u32("0", &u), 0);
    expect_eq_u64("u32 val 0", u, 0);
    expect_eq_int("u32 128", ecc2_parse_u32("128", &u), 0);
    expect_eq_u64("u32 val 128", u, 128);
    expect_eq_int("u32 bad", ecc2_parse_u32("12abc", &u), -1);

    char fmt[32];
    expect_eq_str("fmt 64k", ecc2_format_bytes(65536, fmt, sizeof(fmt)), "64 KiB");
    expect_eq_str("fmt 512", ecc2_format_bytes(512, fmt, sizeof(fmt)), "512 B");

    expect_eq_str("basename", ecc2_basename_ptr("/a/b/file.img"), "file.img");
    expect_eq_str("basename bare", ecc2_basename_ptr("file.img"), "file.img");

    char *sib = ecc2_sibling_path("/dir/sub/file.img.ecc2", "other.img");
    expect_eq_str("sibling", sib, "/dir/sub/other.img");
    free(sib);

    expect_eq_int("suffix true", ecc2_has_suffix("a.img.ecc2", ".ecc2") ? 1 : 0, 1);
    expect_eq_int("suffix false", ecc2_has_suffix("a.img", ".ecc2") ? 1 : 0, 0);

    /* Parameter validation */
    expect_eq_int("valid 64k/64", ecc2_validate_params(65536, 64, NULL, 0), 0);
    expect_eq_int("valid 4k/16", ecc2_validate_params(4096, 16, NULL, 0), 0);
    expect_eq_int("valid 64k/128", ecc2_validate_params(65536, 128, NULL, 0), 0);
    expect_eq_int("invalid non-4k block", ecc2_validate_params(5000, 16, NULL, 0), -1);
    expect_eq_int("invalid bit_count not mult of K", ecc2_validate_params(65536, 10, NULL, 0), -1);
    expect_eq_int("invalid zero bits", ecc2_validate_params(65536, 0, NULL, 0), -1);

    /* Header round-trip test */
    FILE *tmp = tmpfile();
    if (!tmp) {
        fputs("FAIL tmpfile\n", stderr);
        return 1;
    }
    ecc2_header w = {
        .version = ECC2_FORMAT_VERSION,
        .flags = 0,
        .subblock_size = 4096,
        .block_size = 65536,
        .bit_count = 64,
        .gf_poly = 0x1100b,
        .ecc_bytes_per_block = 128,
        .file_size = 200000,
        .block_count = 4,
        .filename_len = 8,
        .filename = "test.img",
    };
    expect_eq_int("header_write", ecc2_header_write(tmp, &w), 0);
    rewind(tmp);

    ecc2_header r;
    char err[256] = {0};
    expect_eq_int("header_read", ecc2_header_read(tmp, &r, err, sizeof(err)), 0);
    expect_eq_u64("hdr file_size", r.file_size, 200000);
    expect_eq_u64("hdr block_count", r.block_count, 4);
    expect_eq_str("hdr filename", r.filename, "test.img");
    ecc2_header_free(&r);
    fclose(tmp);

    return failures == 0 ? 0 : 1;
}
